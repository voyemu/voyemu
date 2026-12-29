package com.voyemu.api;

import android.os.IBinder;
import android.os.ParcelFileDescriptor;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Map;

/** Only fixed read commands; no public port, shell, or arbitrary Binder endpoint. */
final class ViewServer implements AutoCloseable {
    private static final String OWNER = "/data/local/tmp/voyemu-ui-viewserver.owner";

    /** The largest window dump read; a larger dump keeps its leading complete lines. */
    static final int DUMP_LIMIT = 3 * 1024 * 1024;

    /** The most windows that one LIST may name across all displays. */
    static final int LIST_LIMIT = 1024;

    private volatile Object manager;
    private volatile int port;
    private volatile Socket updates;
    private volatile boolean closed;
    private java.util.function.Consumer<String> listener;

    void onInvalidation(java.util.function.Consumer<String> listener) {
        this.listener = listener;
    }

    /** A reply, or for a window dump over the limit its leading lines up to the last line break. */
    static final class Reply {
        final String text;
        final boolean truncated;

        Reply(String text, boolean truncated) {
            this.text = text;
            this.truncated = truncated;
        }
    }

    static final class Window {
        final String hash, title;
        Integer display, ownerUid, type;
        Integer sessionPid, sessionUid, order;
        boolean repeatedWmsHeading;
        String sessionId, token, client;
        Boolean currentFocus, obscured;
        String ownerPackage;
        int[] frame;
        boolean transformed, surfaceHidden, surfaceTransparent;
        Boolean touchable, visible, hasSurface, focusable, drawn, viewVisible;

        Window(String hash, String title) {
            this.hash = hash;
            this.title = title;
        }
    }

    private synchronized int start() throws Exception {
        if (closed) {
            throw new IllegalStateException("viewserver_closed");
        }

        if (port != 0) {
            return port;
        }

        GuestPhase.mark(
                GuestPhase.Phase.SERVER_START_BEGIN, android.os.SystemClock.uptimeMillis(), -1);
        Class<?> properties = Class.forName("android.os.SystemProperties");
        java.lang.reflect.Method get = properties.getMethod("get", String.class);
        String secure = (String) get.invoke(null, "ro.secure"),
                debug = (String) get.invoke(null, "ro.debuggable");

        if (!"0".equals(secure) && !"1".equals(debug)) {
            throw new IllegalStateException("viewserver_debug_gate");
        }

        Class<?> global = Class.forName("android.view.WindowManagerGlobal");
        manager = global.getMethod("getWindowManagerService").invoke(null);
        Class<?> type = Class.forName("android.view.IWindowManager");

        String boot = bootId();

        if ((Boolean) type.getMethod("isViewServerRunning").invoke(manager)) {
            // Never attach to an existing server. Stop it only when an observer of this boot
            // started it and has exited without stopping it; any other server is foreign.
            if (!ViewServerOwner.stale(read(OWNER), boot, ViewServer::processStart)) {
                throw new IllegalStateException("viewserver_owner_conflict");
            }

            type.getMethod("stopViewServer").invoke(manager);

            if ((Boolean) type.getMethod("isViewServerRunning").invoke(manager)) {
                throw new IllegalStateException("viewserver_owner_conflict");
            }
        }

        // A bounded deterministic port set is guest-only.
        for (int candidate = 4939; candidate < 4947; ++candidate) {
            if ((Boolean) type.getMethod("startViewServer", int.class).invoke(manager, candidate)) {
                int self = android.os.Process.myPid();
                Long started = processStart(self);

                if (boot != null && started != null) {
                    writeOwner(ViewServerOwner.record(boot, self, started, candidate));
                }

                port = candidate;
                watch();
                GuestPhase.mark(
                        GuestPhase.Phase.SERVER_START_END,
                        android.os.SystemClock.uptimeMillis(),
                        -1);

                return port;
            }
        }

        throw new IllegalStateException("viewserver_start_failed");
    }

    private static String read(String path) {
        try {
            byte[] bytes = java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(path));

            return bytes.length > 4096 ? null : new String(bytes, StandardCharsets.US_ASCII);
        } catch (java.io.IOException | SecurityException unavailable) {
            return null;
        }
    }

    private static String bootId() {
        String id = read("/proc/sys/kernel/random/boot_id");

        return id == null ? null : id.trim();
    }

    private static Long processStart(int pid) {
        return ViewServerOwner.startTime(read("/proc/" + pid + "/stat"));
    }

    private static void writeOwner(String record) {
        java.nio.file.Path target = java.nio.file.Paths.get(OWNER),
                pending = java.nio.file.Paths.get(OWNER + "." + android.os.Process.myPid());

        try {
            java.nio.file.Files.write(pending, record.getBytes(StandardCharsets.US_ASCII));
            java.nio.file.Files.move(
                    pending, target, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        } catch (java.io.IOException | SecurityException unavailable) {
            // Without a record a later observer treats the server as foreign, as before.
            try {
                java.nio.file.Files.deleteIfExists(pending);
            } catch (java.io.IOException | SecurityException ignored) {
                // Best-effort cleanup of the pending record.
            }
        }
    }

    private static void removeOwner() {
        try {
            java.nio.file.Files.deleteIfExists(java.nio.file.Paths.get(OWNER));
        } catch (java.io.IOException | SecurityException ignored) {
            // A record of an exited owner lets the next observer release the server.
        }
    }

    /**
     * Stops the server this observer started, without the monitor, for a process that is about to
     * halt while another thread may hold it.
     */
    void releaseBeforeHalt() {
        Object owned = manager;

        if (port == 0 || owned == null) {
            return;
        }

        try {
            Class.forName("android.view.IWindowManager").getMethod("stopViewServer").invoke(owned);
            removeOwner();
        } catch (ReflectiveOperationException | RuntimeException ignored) {
            // checkstyle-allow IllegalCatch: the halt follows whatever the release throws
            // The owner record lets the next observer release the server.
        }
    }

    // A literal IPv4 loopback address needs no name resolution.
    @SuppressWarnings("AddressSelection")
    private void watch() {
        Thread watcher =
                new Thread(
                        () -> {
                            try (Socket socket = new Socket()) {
                                updates = socket;
                                socket.connect(new InetSocketAddress("127.0.0.1", port), 2000);
                                socket.setSoTimeout(1000);
                                socket.getOutputStream()
                                        .write("AUTOLIST\n".getBytes(StandardCharsets.US_ASCII));
                                InputStream input = socket.getInputStream();

                                while (!closed) {
                                    String line;

                                    try {
                                        line = updateLine(input);
                                    } catch (java.net.SocketTimeoutException timeout) {
                                        continue;
                                    }

                                    if (line == null) {
                                        break;
                                    }

                                    if (!"LIST UPDATE".equals(line)
                                            && !"ACTION_FOCUS UPDATE".equals(line)) {
                                        throw new IllegalStateException(
                                                "viewserver_autolist_format");
                                    }

                                    if (listener != null) {
                                        listener.accept(line);
                                    }
                                }
                            } catch (Exception error) {
                                // checkstyle-allow IllegalCatch: the watcher thread reports any end
                                // as a source gap
                                if (!closed && listener != null) {
                                    listener.accept("SOURCE GAP");
                                }
                            } finally {
                                updates = null;
                            }
                        },
                        "voyemu-viewserver-events");

        watcher.setDaemon(true);
        watcher.start();
    }

    private static String updateLine(InputStream input) throws Exception {
        StringBuilder line = new StringBuilder();

        for (; ; ) {
            int value = input.read();

            if (value < 0) {
                return null;
            }

            if (value == 10) {
                return line.toString();
            }

            if (value == 13) {
                continue;
            }

            if (line.length() >= 64 || value > 127) {
                throw new IllegalStateException("viewserver_autolist_format");
            }

            line.append((char) value);
        }
    }

    // A literal IPv4 loopback address needs no name resolution.
    @SuppressWarnings("AddressSelection")
    private Reply command(String command, long deadline, boolean interruptible) throws Exception {
        int ownedPort = start();
        int timeout =
                (int) Math.max(1, Math.min(5000, deadline - android.os.SystemClock.uptimeMillis()));

        try (Socket socket = new Socket()) {
            socket.connect(
                    new InetSocketAddress("127.0.0.1", ownedPort),
                    interruptible ? Math.min(timeout, 250) : timeout);
            socket.getOutputStream().write((command + "\n").getBytes(StandardCharsets.US_ASCII));
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            InputStream input = socket.getInputStream();
            String tail = "";

            for (; ; ) {
                if (android.os.SystemClock.uptimeMillis() >= deadline) {
                    throw new IllegalStateException("deadline");
                }

                int count =
                        interruptible
                                ? readInterruptibly(socket, input, buffer, deadline)
                                : readBefore(socket, input, buffer, deadline);

                if (count < 0) {
                    break;
                }

                if (bytes.size() + count > DUMP_LIMIT) {
                    if (!command.startsWith("DUMP ")) {
                        throw new IllegalStateException("dump_limit");
                    }

                    // Keep the leading lines of an oversized window instead of losing it whole.
                    bytes.write(buffer, 0, DUMP_LIMIT - bytes.size());

                    return new Reply(decode(bytes.toByteArray(), lastLineEnd(bytes)), true);
                }

                bytes.write(buffer, 0, count);

                if (command.startsWith("DUMP ")) {
                    tail +=
                            new String(
                                    buffer,
                                    Math.max(0, count - 8),
                                    Math.min(8, count),
                                    StandardCharsets.US_ASCII);

                    if (tail.length() > 8) {
                        tail = tail.substring(tail.length() - 8);
                    }

                    if (ViewDump.terminal(tail)) {
                        String complete = ViewDump.complete(bytes.toByteArray());

                        if (complete != null) {
                            return new Reply(complete, false);
                        }
                    }
                }
            }

            return new Reply(decode(bytes.toByteArray(), bytes.size()), false);
        }
    }

    /** Reads with a socket timeout recomputed for every read, so the reply ends by the deadline. */
    private static int readBefore(Socket socket, InputStream input, byte[] buffer, long deadline)
            throws Exception {
        long remaining = deadline - android.os.SystemClock.uptimeMillis();

        if (remaining <= 0) {
            throw new IllegalStateException("deadline");
        }

        socket.setSoTimeout((int) Math.min(5000, remaining));

        try {
            return input.read(buffer);
        } catch (java.net.SocketTimeoutException timeout) {
            if (android.os.SystemClock.uptimeMillis() >= deadline) {
                throw new IllegalStateException("deadline");
            }

            throw timeout;
        }
    }

    private static String decode(byte[] bytes, int length) throws Exception {
        return StandardCharsets.UTF_8
                .newDecoder()
                .onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT)
                .decode(ByteBuffer.wrap(bytes, 0, length))
                .toString();
    }

    // A line break byte never occurs inside a UTF-8 sequence, so the cut decodes.
    private static int lastLineEnd(ByteArrayOutputStream bytes) {
        byte[] data = bytes.toByteArray();
        int end = data.length;

        while (end > 0 && data[end - 1] != 10) {
            --end;
        }

        return end;
    }

    private static int readInterruptibly(
            Socket socket, InputStream input, byte[] buffer, long deadline) throws Exception {
        long readDeadline = Math.min(deadline, android.os.SystemClock.uptimeMillis() + 5000);

        for (; ; ) {
            long now = android.os.SystemClock.uptimeMillis();

            if (Thread.currentThread().isInterrupted() || now >= deadline) {
                throw new IllegalStateException("deadline");
            }

            if (now >= readDeadline) {
                throw new java.net.SocketTimeoutException();
            }

            socket.setSoTimeout((int) Math.min(250, readDeadline - now));

            try {
                return input.read(buffer);
            } catch (java.net.SocketTimeoutException pending) {
                /* Poll for the owned worker's cancellation. */
            }
        }
    }

    Map<String, Window> list(long deadline) throws Exception {
        GuestPhase.mark(GuestPhase.Phase.LIST_BEGIN, android.os.SystemClock.uptimeMillis(), -1);
        Map<String, Window> result = parseList(command("LIST", deadline, false).text);
        GuestPhase.mark(GuestPhase.Phase.LIST_END, android.os.SystemClock.uptimeMillis(), -1);

        return result;
    }

    // Dropping trailing empty lines is intended.
    @SuppressWarnings("StringSplitter")
    static Map<String, Window> parseList(String text) {
        Map<String, Window> result = new LinkedHashMap<>();
        String[] lines = text.split("\\r?\\n");
        boolean done = false;

        for (String line : lines) {
            if ("DONE.".equals(line)) {
                done = true;
                continue;
            }

            // Each screen reads at most its own topmost windows; this bound only limits memory.
            if (done || result.size() >= LIST_LIMIT) {
                throw new IllegalStateException("window_limit");
            }

            int separator = line.indexOf(' ');

            if (separator < 1 || !line.substring(0, separator).matches("[a-fA-F0-9]{1,8}")) {
                throw new IllegalStateException("window_list_format");
            }

            String hash = line.substring(0, separator).toLowerCase(java.util.Locale.ROOT);

            if (result.put(hash, new Window(hash, line.substring(separator + 1))) != null) {
                throw new IllegalStateException("window_duplicate");
            }
        }

        if (!done) {
            throw new IllegalStateException("window_list_incomplete");
        }

        return result;
    }

    Reply dump(Window window, long deadline, boolean interruptible) throws Exception {
        if (!window.hash.matches("[a-f0-9]{1,8}")) {
            throw new IllegalStateException("window_identity");
        }

        return command("DUMP " + window.hash, deadline, interruptible);
    }

    // ByteArrayOutputStream.toString(Charset) needs API 33; the guest is API 28 or 30.
    @SuppressWarnings("JdkObsolete")
    static String metadata(long deadline) throws Exception {
        GuestPhase.mark(GuestPhase.Phase.WM_BEGIN, android.os.SystemClock.uptimeMillis(), -1);
        IBinder binder =
                (IBinder)
                        Class.forName("android.os.ServiceManager")
                                .getMethod("getService", String.class)
                                .invoke(null, "window");
        ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
        final Throwable[] failure = new Throwable[1];
        Thread writer =
                new Thread(
                        () -> {
                            try {
                                binder.dump(
                                        pipe[1].getFileDescriptor(),
                                        new String[] {"-a", "windows"});
                            } catch (Throwable error) {
                                // checkstyle-allow IllegalCatch: the dump thread hands any failure
                                // to its caller
                                failure[0] = error;
                            } finally {
                                try {
                                    pipe[1].close();
                                } catch (java.io.IOException ignored) {
                                    // Best-effort close of the write end after the dump.
                                }
                            }
                        },
                        "voyemu-wm-dump");
        writer.setDaemon(true);
        writer.start();
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();

        try (InputStream input = new ParcelFileDescriptor.AutoCloseInputStream(pipe[0])) {
            byte[] buffer = new byte[4096];
            int count;

            for (; ; ) {
                android.system.StructPollfd poll = new android.system.StructPollfd();
                poll.fd = pipe[0].getFileDescriptor();
                poll.events = (short) android.system.OsConstants.POLLIN;
                long remaining = deadline - android.os.SystemClock.uptimeMillis();

                if (remaining <= 0
                        || android.system.Os.poll(
                                        new android.system.StructPollfd[] {poll},
                                        (int) Math.min(remaining, 1000))
                                == 0) {
                    if (remaining <= 0) {
                        throw new IllegalStateException("deadline");
                    }

                    continue;
                }

                count = input.read(buffer);

                if (count < 0) {
                    break;
                }

                if (bytes.size() + count > 2 * 1024 * 1024) {
                    throw new IllegalStateException("wm_dump_limit");
                }

                bytes.write(buffer, 0, count);
            }
        }

        writer.join(1000);

        if (writer.isAlive() || failure[0] != null) {
            throw new IllegalStateException("wm_dump_failed");
        }

        GuestPhase.mark(GuestPhase.Phase.WM_END, android.os.SystemClock.uptimeMillis(), -1);

        return bytes.toString("UTF-8");
    }

    static void assignDisplays(Map<String, Window> windows, String metadata) {
        WindowMetadata.assignDisplays(windows, metadata);
    }

    static String identities(Map<String, Window> windows, java.util.Set<Integer> displays) {
        return WindowMetadata.identities(windows, displays);
    }

    @Override
    public synchronized void close() {
        closed = true;

        if (updates != null) {
            try {
                updates.close();
            } catch (java.io.IOException ignored) {
                // Best-effort close while the server stops.
            }
        }

        if (port != 0) {
            try {
                Class.forName("android.view.IWindowManager")
                        .getMethod("stopViewServer")
                        .invoke(manager);
                removeOwner();
            } catch (ReflectiveOperationException ignored) {
                // The window manager may already have stopped its view server.
            }

            port = 0;
        }
    }
}

package com.voyemu.output;

import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructPollfd;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Future;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Stream the API 30 AMS dump off the main thread. No shell, persisted dump or owner cache. */
final class ActivitySnapshot extends InputStream {
    private static final String RESUMED = "    mResumedActivity: ";
    private static final Pattern RECORD =
            Pattern.compile("ActivityRecord\\{[0-9a-f]+ u[0-9]+ [\\w.]+/[\\w.$]+ t[0-9]+\\}");
    private static final Pattern COMPONENT =
            Pattern.compile("mActivityComponent=(\\w+(?:\\.\\w+)*)/(\\.?[\\w$]+(?:\\.[\\w$]+)*)");
    // A blocked Binder transaction is not interruptible on all Android releases. Never start
    // a second Binder thread behind one, even if the reader has already timed out.
    private static final ThreadPoolExecutor BINDER = executor("NavigationBinder");
    private final StructPollfd[] descriptors = {new StructPollfd()};
    private final long deadline;
    private long observed = -1;

    static final class Result {
        final String owner;
        final long observed;

        Result(String owner, long observed) {
            this.owner = owner;
            this.observed = observed;
        }
    }

    static ThreadPoolExecutor executor(String name) {
        return new ThreadPoolExecutor(
                0,
                1,
                500,
                TimeUnit.MILLISECONDS,
                new ArrayBlockingQueue<Runnable>(1),
                task -> new Thread(task, name));
    }

    private ActivitySnapshot(ParcelFileDescriptor input, long deadline) {
        this.deadline = deadline;
        descriptors[0].fd = input.getFileDescriptor();
        descriptors[0].events = (short) OsConstants.POLLIN;
    }

    private int remaining() throws IOException {
        int ms = (int) (deadline - SystemClock.elapsedRealtime());

        if (ms <= 0) {
            throw new IOException("Activity snapshot expired");
        }

        return ms;
    }

    @Override
    public int read(byte[] buffer, int offset, int size) throws IOException {
        try {
            if (Os.poll(descriptors, remaining()) == 0) {
                throw new IOException("Activity snapshot timeout");
            }

            // A slow lookup or wait for the first byte only spends the request deadline.
            // Once readable, the pipe may already contain the entire activity history.
            if (observed < 0) {
                observed = SystemClock.elapsedRealtime();
            }

            int count = Os.read(descriptors[0].fd, buffer, offset, size);

            return count == 0 ? -1 : count;
        } catch (ErrnoException e) {
            throw new IOException(e);
        }
    }

    @Override
    public int read() throws IOException {
        byte[] one = new byte[1];

        return read(one, 0, 1) < 0 ? -1 : one[0] & 255;
    }

    private static Void dump(ParcelFileDescriptor writer) throws Exception {
        try (ParcelFileDescriptor output = writer) {
            IBinder service =
                    (IBinder)
                            Class.forName("android.os.ServiceManager")
                                    .getMethod("getService", String.class)
                                    .invoke(null, "activity");

            if (service == null) {
                throw new IOException("ActivityManager unavailable");
            }

            service.dump(output.getFileDescriptor(), new String[] {"-a", "activities"});
        }

        return null;
    }

    static Result read(int id, long deadline)
            throws IOException, ExecutionException, TimeoutException, InterruptedException {
        ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();

        try (ParcelFileDescriptor input = pipe[0];
                ParcelFileDescriptor output = pipe[1]) {
            ActivitySnapshot stream = new ActivitySnapshot(input, deadline);
            stream.remaining();
            Future<Void> writer = BINDER.submit(() -> dump(output));

            try (BufferedReader reader =
                    new BufferedReader(new InputStreamReader(stream, StandardCharsets.UTF_8))) {
                String owner = resumed(reader, id);

                if (owner == null) {
                    // A malformed record may have been rejected before the end of a full pipe.
                    return null;
                }

                // EOF alone is not success: a failed Binder can also close its end of the pipe.
                writer.get(stream.remaining(), TimeUnit.MILLISECONDS);

                return new Result(owner, stream.observed);
            } finally {
                writer.cancel(true);
                BINDER.purge();
            }
        }
    }

    // The label renders the Intent (possibly an alias). Only accept a unique live record in
    // the selected display, never the focused activity in the global footer.
    private static final class ResumedActivity {
        String label, component;
        boolean matching, history, active, attached;

        boolean accept(String line) {
            if (line.startsWith(RESUMED)) {
                if (label != null) {
                    return false;
                }

                label = line.substring(RESUMED.length());

                return RECORD.matcher(label).matches();
            }

            if (label == null) {
                return true;
            }

            String field = line.trim();

            if (field.startsWith("* ")) {
                matching = field.startsWith("* Hist #") && field.endsWith(": " + label);

                if (matching && history) {
                    return false;
                }

                history |= matching;
            } else if (matching) {
                if (field.startsWith("app=")) {
                    attached = field.startsWith("app=ProcessRecord{");
                } else if (field.startsWith("state=")) {
                    active = field.startsWith("state=RESUMED ");
                } else if (field.startsWith("mActivityComponent=")) {
                    Matcher m = COMPONENT.matcher(field);

                    if (component != null || !m.matches()) {
                        return false;
                    }

                    String pkg = m.group(1), activity = m.group(2);
                    component = pkg + "/" + (activity.startsWith(".") ? pkg : "") + activity;
                }
            }

            return true;
        }
    }

    private static String resumed(BufferedReader input, int id) throws IOException {
        String header = "Display #" + id + " (activities from top to bottom):";
        String title;

        do {
            title = input.readLine();

            if (title == null) {
                return null;
            }
        } while (!"ACTIVITY MANAGER ACTIVITIES (dumpsys activity activities)".equals(title));

        boolean selected = false;
        boolean complete = false;
        ResumedActivity record = null;

        for (String line; (line = input.readLine()) != null; ) {
            if (line.startsWith("Display #")) {
                selected = line.equals(header);

                if (selected) {
                    if (record != null || complete) {
                        return null;
                    }

                    record = new ResumedActivity();
                }
            } else if (line.endsWith("ActivityStackSupervisor state:")
                    && line.trim().equals("ActivityStackSupervisor state:")) {
                // Unfiltered API 30 activities dump: supervisor follows every display history.
                complete = true;
                selected = false;
            } else if (selected && !record.accept(line)) {
                return null;
            }
        }

        return complete
                        && record != null
                        && record.active
                        && record.attached
                        && record.component != null
                ? record.component + " " + record.label
                : null;
    }
}

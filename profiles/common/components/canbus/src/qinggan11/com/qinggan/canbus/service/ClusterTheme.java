package com.qinggan.canbus.service;

import android.app.ActivityManager;
import android.app.ActivityOptions;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;
import android.view.Display;

import com.qinggan.canbus.VehicleState;

import java.util.Map;

/**
 * Qinggan11 cluster theme: the QGAPI cluster service and the CAN theme fields share the persisted
 * selection; the cluster shows themes 1, 2 and 4 and their skins.
 */
final class ClusterTheme {
    private final Context context;
    private final ClusterThemeStore store;
    private volatile ClusterThemeBinder binder;

    ClusterTheme(Context context) {
        this.context = context;
        store =
                new ClusterThemeStore(
                        context.getSharedPreferences("voyemu-cluster-theme", Context.MODE_PRIVATE),
                        CanBusState.systemProp("persist.sys.qg.currenttheme", "default"));
    }

    static boolean validSkin(int value) {
        return value == 1 || value == 1001 || value >= 3001 && value <= 3003;
    }

    static boolean validMode(int value) {
        return value == 1 || value == 2 || value == 4;
    }

    int mode() {
        return store.mode();
    }

    int skin() {
        return store.skin();
    }

    int[] snapshot() {
        return store.snapshot();
    }

    /**
     * Applies a valid CAN write of IPK_THEM_MODE or IPK_THEME_SKIN and reports both fields; a skin
     * selects its theme as ThemeUtils.getThemeIdBySkin.
     */
    boolean write(VehicleState field, int value, Map<VehicleState, Integer> changed) {
        if (field == VehicleState.IPK_THEM_MODE ? !validMode(value) : !validSkin(value)) {
            return false;
        }

        if (field == VehicleState.IPK_THEM_MODE) {
            store.setMode(value);
        } else {
            store.setModeAndSkin((value + 999) / 1000, value);
        }

        changed.put(VehicleState.IPK_THEM_MODE, store.mode());
        changed.put(VehicleState.IPK_THEME_SKIN, store.skin());

        return true;
    }

    /** Publishes the current theme to the cluster service subscribers. */
    void changed() {
        ClusterThemeBinder current = binder;

        if (current != null) {
            current.changed();
        }
    }

    /** Registers qg.cluster.service; a recreated service keeps the binder and its subscribers. */
    synchronized void register(CanBusStubService canbus) {
        if (binder == null) {
            binder = new ClusterThemeBinder(canbus);
            Projection.install(context, binder);
        }

        try {
            Class.forName("android.os.ServiceManager")
                    .getMethod("addService", String.class, IBinder.class)
                    .invoke(null, "qg.cluster.service", binder);
        } catch (ReflectiveOperationException e) {
            Log.e("CanBusStub", "failed to register qg.cluster.service", e);
        }
    }

    // The instrument activity fills its parent. Size its private video pipe from the
    // prepared NAV input (not the public display), then verify the negotiated metrics.
    static final class Projection implements ClusterThemeBinder.Receiver {
        private static final ComponentName ACTIVITY =
                new ComponentName(
                        "com.baidu.naviauto",
                        "com.baidu.naviauto.instrument.InstrumentClusterActivity");
        private final Context context;
        private final Handler handler = new Handler(Looper.getMainLooper());
        private final String input;
        private volatile Output current;

        static int[] layout(String value) {
            if (!value.matches("[1-9][0-9]{0,3}x[1-9][0-9]{0,3}@[1-9][0-9]{0,3}")) {
                return null;
            }

            String[] fields = value.split("[x@]");
            int w = Integer.parseInt(fields[0]), h = Integer.parseInt(fields[1]);

            return w <= 4096 && h <= 4096 && w * h <= 1920 * 1080
                    ? new int[] {w, h, Integer.parseInt(fields[2])}
                    : null;
        }

        static void install(Context context, ClusterThemeBinder binder) {
            String input = "";

            try (java.io.BufferedReader file =
                    new java.io.BufferedReader(
                            new java.io.FileReader("/system/etc/voyemu-nav-input"))) {
                String line = file.readLine();

                if (line != null && file.readLine() == null) {
                    input = line;
                }
            } catch (java.io.IOException unavailable) {
                // Other profiles have no declared video input. Preserve OEM subscribers.
            }

            if (!input.isEmpty()) {
                binder.install(new Projection(context, input));
                VehicleStateProvider.navigation = binder::writeNavigationFrame;
            }
        }

        Projection(Context context, String input) {
            this.context = context;
            this.input = input;
        }

        // SMALL and FULL select the presentation, not two separate physical inputs.
        // Refresh package metrics for each show; CanBus may start before Baidu.
        private int[] requested(int view) {
            if ((view != 1 && view != 4) || input.isEmpty()) {
                return null;
            }

            try {
                int dpi =
                        context.getPackageManager()
                                .getResourcesForApplication("com.baidu.naviauto")
                                .getDisplayMetrics()
                                .densityDpi;

                return layout(input + "@" + dpi);
            } catch (android.content.pm.PackageManager.NameNotFoundException | RuntimeException e) {
                // checkstyle-allow IllegalCatch: an unavailable OEM package reports any error
                return null;
            }
        }

        public boolean supports(int view) {
            return requested(view) != null;
        }

        public void open(ClusterThemeBinder.Show show) {
            int[] size = requested(IpkFrames.naviView(show.category));

            handler.post(() -> {
                if (size == null || !show.live()) {
                    show.lost();

                    return;
                }

                current = new Output(show, size);
                current.start();
            });
        }

        public void release(ClusterThemeBinder.Show show) {
            handler.post(() -> {
                Output output = current;

                if (output != null && output.show == show) {
                    current = null;
                    output.close();
                }
            });
        }

        private final java.util.concurrent.atomic.AtomicBoolean reading =
                new java.util.concurrent.atomic.AtomicBoolean();

        public void write(ClusterThemeBinder.Show show, java.io.OutputStream stream)
                throws java.io.IOException {
            if (!reading.compareAndSet(false, true)) {
                return;
            }

            try {
                Output output = current;

                if (output != null && output.show == show) {
                    output.pull(stream);
                }
            } finally {
                reading.set(false);
            }
        }

        private final class Output extends VirtualDisplay.Callback implements Runnable {
            private final ClusterThemeBinder.Show show;
            private final int[] size;
            private VirtualDisplay virtual;
            private ImageReader reader;
            private Display display;
            private long attached, number, last;
            // The first usable buffer is kept until the host takes it: the map can stay
            // still around the readiness reply, and the buffer must not leave a hole.
            private byte[] held;
            private final long started = System.nanoTime();
            private int task = -1;

            Output(ClusterThemeBinder.Show show, int[] size) {
                this.show = show;
                this.size = size;
            }

            void start() {
                try {
                    reader = ImageReader.newInstance(size[0], size[1], PixelFormat.RGBA_8888, 2);
                    virtual =
                            context.getSystemService(DisplayManager.class)
                                    .createVirtualDisplay(
                                            "Cluster-Navi-Display",
                                            size[0],
                                            size[1],
                                            size[2],
                                            reader.getSurface(),
                                            DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY,
                                            this,
                                            handler);

                    if (virtual == null || !show.live()) {
                        close();

                        return;
                    }

                    display = virtual.getDisplay();

                    if (!valid()) {
                        close();

                        return;
                    }

                    ActivityOptions options =
                            ActivityOptions.makeBasic().setLaunchDisplayId(display.getDisplayId());
                    Intent intent =
                            new Intent()
                                    .setComponent(ACTIVITY)
                                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    Log.d(
                            "CanBusStub",
                            "private map display="
                                    + display.getDisplayId()
                                    + " show="
                                    + show.epoch
                                    + " size="
                                    + size[0]
                                    + "x"
                                    + size[1]);
                    context.startActivity(intent, options.toBundle());
                    run();
                } catch (RuntimeException unavailable) {
                    // checkstyle-allow IllegalCatch: a rejected OEM launch reports any error
                    Log.w("CanBusStub", "private map launch: " + unavailable.getClass().getName());
                    close();
                }
            }

            private boolean valid() {
                if (display == null || !display.isValid()) {
                    return false;
                }

                android.util.DisplayMetrics actual = new android.util.DisplayMetrics();
                display.getRealMetrics(actual);

                return actual.widthPixels == size[0]
                        && actual.heightPixels == size[1]
                        && actual.densityDpi == size[2]
                        && display.getDisplayId() > 0
                        && (display.getFlags() & Display.FLAG_PRIVATE) != 0
                        && display.getRotation() == 0
                        && reader.getSurface().isValid();
            }

            // TaskInfo.displayId is hidden on API 30. Never infer it from task order.
            private int owner() throws ReflectiveOperationException {
                int found = -1;

                for (ActivityManager.RunningTaskInfo info :
                        context.getSystemService(ActivityManager.class)
                                .getRunningTasks(Integer.MAX_VALUE)) {
                    if (info.getClass().getField("displayId").getInt(info)
                            == display.getDisplayId()) {
                        if (found != -1
                                || !ACTIVITY.equals(info.topActivity)
                                || !ACTIVITY.equals(info.baseActivity)) {
                            return -2;
                        }

                        found = info.taskId;
                    }
                }

                return found;
            }

            @Override
            public synchronized void run() {
                try {
                    if (reader == null
                            || !show.live()
                            || !valid()
                            || (number == 0 && System.nanoTime() - started > 10_000_000_000L)) {
                        close();

                        return;
                    }

                    int observed = owner();

                    if (observed < -1 || (task >= 0 && task != observed)) {
                        close();

                        return;
                    }

                    if (task < 0 && observed >= 0) {
                        task = observed;
                        attached = System.nanoTime();
                    }

                    if (task >= 0 && number == 0) {
                        // Drain pre-attachment buffers. Task identity, private Surface and a
                        // post-attachment buffer are all required before answering the callback.
                        try (Image image = reader.acquireLatestImage()) {
                            if (image != null && image.getTimestamp() > attached) {
                                validate(image);
                                held = rows(image);
                                last = image.getTimestamp();
                                number++;

                                if (owner() != task
                                        || !show.attached(display.getDisplayId(), attached, task)) {
                                    close();

                                    return;
                                }
                            }
                        }
                    }

                    handler.postDelayed(this, 100);
                } catch (ReflectiveOperationException | RuntimeException unavailable) {
                    // checkstyle-allow IllegalCatch: the owner probe reports any failure kind
                    Log.w("CanBusStub", "private map owner: " + unavailable.getClass().getName());
                    close();
                }
            }

            private void validate(Image image) {
                if (image.getFormat() != PixelFormat.RGBA_8888
                        || image.getWidth() != size[0]
                        || image.getHeight() != size[1]
                        || image.getPlanes().length != 1
                        || image.getPlanes()[0].getPixelStride() != 4
                        || image.getTimestamp() > System.nanoTime()) {
                    throw new IllegalStateException("unexpected private Surface buffer");
                }
            }

            // Copies the unpadded rows out of a validated RGBA buffer.
            private byte[] rows(Image image) {
                Image.Plane plane = image.getPlanes()[0];
                int stride = plane.getRowStride(), row = size[0] * 4;
                java.nio.ByteBuffer bytes = plane.getBuffer().slice();

                if (stride < row || (long) stride * (size[1] - 1) + row > bytes.remaining()) {
                    throw new IllegalStateException("unexpected private Surface buffer");
                }

                byte[] pixels = new byte[row * size[1]];

                for (int y = 0; y < size[1]; y++) {
                    bytes.position(y * stride);
                    bytes.get(pixels, row * y, row);
                }

                return pixels;
            }

            void pull(java.io.OutputStream stream) throws java.io.IOException {
                byte[] pixels;
                String info;

                synchronized (this) {
                    if (reader == null || number == 0 || !show.live()) {
                        return;
                    }

                    try (Image image = reader.acquireLatestImage()) {
                        if (!valid() || owner() != task) {
                            close();

                            return;
                        }

                        if (image == null || image.getTimestamp() <= last) {
                            // Nothing newer arrived; the held buffer is the current frame.
                            if (held == null) {
                                return;
                            }

                            pixels = held;
                        } else {
                            validate(image);
                            pixels = rows(image);
                            // A new buffer supersedes the held one; each frame is sent once.
                            held = null;
                            last = image.getTimestamp();
                        }

                        String header = show.header();

                        if (!valid() || owner() != task || header == null) {
                            close();

                            return;
                        }

                        info =
                                header
                                        + " "
                                        + display.getDisplayId()
                                        + " "
                                        + size[0]
                                        + " "
                                        + size[1]
                                        + " "
                                        + attached
                                        + " "
                                        + (++number)
                                        + " "
                                        + last
                                        + " "
                                        + System.nanoTime()
                                        + "\n";
                    } catch (ReflectiveOperationException | RuntimeException lost) {
                        // checkstyle-allow IllegalCatch: the owner probe reports any failure kind
                        close();

                        return;
                    }
                }

                // Only one delivery leaves the hold; a blocked pipe cannot replay the frame.
                synchronized (this) {
                    if (held == pixels) {
                        held = null;
                    }
                }

                deliverFrame(pixels, info, stream);
            }

            // No Binder, IVC or display lock is held across a potentially blocked pipe. A close
            // during the transfer leaves an incomplete frame, not a stale reply.
            private void deliverFrame(byte[] pixels, String info, java.io.OutputStream stream)
                    throws java.io.IOException {
                stream.write(info.getBytes(java.nio.charset.StandardCharsets.US_ASCII));
                stream.write(pixels, 0, pixels.length - 1);

                if (!transferAlive()) {
                    return;
                }

                stream.write(pixels[pixels.length - 1]);
            }

            // Whether the transfer may still deliver: a close during a blocked pipe leaves an
            // incomplete frame, not a stale reply.
            private boolean transferAlive() {
                synchronized (this) {
                    try {
                        if (reader == null || !valid() || !show.live() || owner() != task) {
                            close();

                            return false;
                        }

                        return true;
                    } catch (ReflectiveOperationException | RuntimeException lost) {
                        // checkstyle-allow IllegalCatch: the owner probe reports any failure kind
                        close();

                        return false;
                    }
                }
            }

            @Override
            public void onStopped() {
                close();
            }

            @Override
            public void onPaused() {
                close();
            }

            synchronized void close() {
                handler.removeCallbacks(this);
                show.lost();
                held = null;

                if (virtual != null) {
                    virtual.release();
                    virtual = null;
                }

                if (reader != null) {
                    reader.close();
                    reader = null;
                }
            }
        }
    }
}

package com.voyemu.api;

import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.FileInputStream;
import java.io.InputStream;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;
import java.util.UUID;

/**
 * Closed owner-authenticated API28 and profile-scoped API30 tree observer; no shell or arbitrary
 * code endpoint.
 */
public final class ObserverMain {
    private static final int MAX_NODES = 12000, MAX_WINDOWS = 64, MAX_BYTES = 6 * 1024 * 1024;
    // Room for the window and screen fields that cutting nodes adds to the response.
    private static final int OUTPUT_SLACK = 64 * 1024;
    private static final ThreadLocal<Long> DEADLINES = new ThreadLocal<>();
    private static final DisplayFence DISPLAYS = new DisplayFence(ObserverMain::displayGeometry);
    private static final String EPOCH = UUID.randomUUID().toString();
    private static final EventJournal JOURNAL = new EventJournal(2048, 1024 * 1024);
    private static final ViewServer VIEW_SERVER = new ViewServer();
    private static final java.util.concurrent.Semaphore READERS =
            new java.util.concurrent.Semaphore(4);
    private static final SnapshotGate SNAPSHOTS = new SnapshotGate();
    private static final java.util.concurrent.ConcurrentHashMap<String, Long> SUBSCRIPTIONS =
            new java.util.concurrent.ConcurrentHashMap<>();
    private static volatile long sourceDeadline;
    private static ObserverSource source;
    private static volatile boolean running = true;
    private static HandlerThread callbacks;
    private static UiAutomation automation;
    private static Method disconnect;

    private ObserverMain() {}

    private static void check(boolean condition, String reason) {
        if (!condition) {
            throw new IllegalStateException(reason);
        }

        if (Thread.currentThread().isInterrupted()
                || (DEADLINES.get() != null && SystemClock.uptimeMillis() >= DEADLINES.get())) {
            throw new IllegalStateException("deadline");
        }
    }

    private static String boot() throws Exception {
        try (InputStream in = new FileInputStream("/proc/sys/kernel/random/boot_id")) {
            byte[] bytes = new byte[64];
            int size = in.read(bytes);
            String id = new String(bytes, 0, size, StandardCharsets.UTF_8).trim();
            check(
                    id.matches("[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}"),
                    "boot_identity");

            return id;
        }
    }

    private static JSONArray bounds(int[] value) throws Exception {
        return new JSONArray(value);
    }

    private static void phase(GuestPhase.Phase phase) {
        GuestPhase.mark(phase, SystemClock.uptimeMillis(), -1);
    }

    private static synchronized void connect() throws Exception {
        if (automation != null) {
            return;
        }

        Class<?> connectionType = Class.forName("android.app.IUiAutomationConnection");
        Object connection =
                Class.forName("android.app.UiAutomationConnection")
                        .getDeclaredConstructor()
                        .newInstance();
        Constructor<UiAutomation> ctor =
                UiAutomation.class.getDeclaredConstructor(Looper.class, connectionType);
        ctor.setAccessible(true);
        UiAutomation candidate = ctor.newInstance(callbacks.getLooper(), connection);
        Method start = UiAutomation.class.getDeclaredMethod("connect", int.class);
        start.setAccessible(true);
        // API24 flag1 preserves existing accessibility services and their behavior.
        Method candidateDisconnect = UiAutomation.class.getDeclaredMethod("disconnect");
        candidateDisconnect.setAccessible(true);
        boolean connected = false;

        try {
            start.invoke(candidate, UiAutomation.FLAG_DONT_SUPPRESS_ACCESSIBILITY_SERVICES);
            AccessibilityServiceInfo info = candidate.getServiceInfo();
            check(info != null, "accessibility_service");
            info.flags |=
                    AccessibilityServiceInfo.FLAG_REPORT_VIEW_IDS
                            | AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
                            | AccessibilityServiceInfo.FLAG_INCLUDE_NOT_IMPORTANT_VIEWS;
            candidate.setOnAccessibilityEventListener(event -> {
                try {
                    // Do not copy text, descriptions, Parcelable data, or source nodes from
                    // callbacks.
                    JSONObject safe =
                            new JSONObject()
                                    .put("type", event.getEventType())
                                    .put("window_id", event.getWindowId())
                                    .put("package", Geometry.text(event.getPackageName(), false))
                                    .put("event_uptime_ms", event.getEventTime())
                                    .put("clock_domain", "android_uptime_ms")
                                    .put("coverage", "accessibility_events_default_display");
                    JOURNAL.append(SystemClock.uptimeMillis(), safe.toString());

                } catch (JSONException error) {
                    JOURNAL.append(SystemClock.uptimeMillis(), "{\"type\":\"callback_data_gap\"}");
                }
            });
            candidate.setServiceInfo(info);
            automation = candidate;
            disconnect = candidateDisconnect;
            connected = true;
        } finally {
            if (!connected) {
                releaseCandidate(candidate, candidateDisconnect, connectionType, connection);
            }
        }
    }

    private static void releaseCandidate(
            UiAutomation candidate,
            Method candidateDisconnect,
            Class<?> connectionType,
            Object connection) {
        try {
            candidateDisconnect.invoke(candidate);
        } catch (ReflectiveOperationException ignored) {
            // Best-effort release; the original connection failure propagates.
        }

        // UiAutomation.connect may register the connection before its callback times out.
        // Its own disconnect then rejects the not-yet-connected client state. Release
        // only this candidate connection; never unregister a different observer.
        try {
            connectionType.getMethod("disconnect").invoke(connection);
        } catch (ReflectiveOperationException ignored) {
            // Best-effort release; the original connection failure propagates.
        }
    }

    private static synchronized void detach() {
        if (automation != null) {
            try {
                if (disconnect != null) {
                    disconnect.invoke(automation);
                }
            } catch (ReflectiveOperationException ignored) {
                // Best-effort release of an observer that is already being dropped.
            }

            automation = null;
            disconnect = null;
        }
    }

    /** Returns the requested surface flags by slot: primary, secondary and rear. */
    private static boolean[] requestedSurfaces(JSONArray requested) throws Exception {
        boolean[] wanted = new boolean[Surfaces.SCREENS.length];

        for (int i = 0; i < requested.length(); ++i) {
            int slot = Surfaces.slot(requested.getString(i));

            if (slot < 0) {
                throw new IllegalArgumentException("unsupported_surface");
            }

            check(!wanted[slot], "duplicate_surface");
            wanted[slot] = true;
        }

        return wanted;
    }

    private static void checkSelector(JSONObject selector) {
        check(
                selector != null && Geometry.resourceId(selector.optString("resource_id")),
                "selector_resource");
        java.util.Iterator<String> keys = selector.keys();

        while (keys.hasNext()) {
            String key = keys.next();
            check("resource_id".equals(key) || "package".equals(key), "selector_key");
        }

        if (selector.has("package")) {
            check(Geometry.packageId(selector.optString("package")), "selector_package");
        }
    }

    private static JSONObject observe(JSONObject request) throws Exception {
        long start = SystemClock.uptimeMillis();
        String beforeBoot = boot();
        JSONArray requested = request.optJSONArray("surfaces");

        if (requested == null) {
            requested = new JSONArray().put("media_primary").put("media_secondary");
        }

        check(
                requested.length() >= 1 && requested.length() <= Surfaces.SCREENS.length,
                "surface_count");
        boolean[] wanted = requestedSurfaces(requested);
        boolean primary = wanted[0], secondary = wanted[1], rear = wanted[2];
        JSONObject selector = request.optJSONObject("selector");

        if (request.has("selector")) {
            checkSelector(selector);
        }

        // Every read uses the attached windows; all_attached is the only scope.
        JSONObject scope = request.optJSONObject("scope");
        check(
                scope == null || "all_attached".equals(scope.optString("windows")),
                "unsupported_scope");
        boolean parallel = request.has("parallel_surfaces");

        if (parallel) {
            check(
                    Boolean.TRUE.equals(request.opt("parallel_surfaces"))
                            && primary
                            && secondary
                            && !rear
                            && selector == null,
                    "parallel_surfaces_unsupported");
        }

        return attached(selector, wanted, start, beforeBoot, parallel);
    }

    private static byte[] line(InputStream in) throws Exception {
        ByteArrayOutputStream value = new ByteArrayOutputStream();

        for (; ; ) {
            int next = in.read();
            check(next >= 0, "incomplete_request");

            if (next == 10) {
                return value.toByteArray();
            }

            check(value.size() < 8192, "request_limit");
            value.write(next);
        }
    }

    private static java.util.List<OwnedWindowProof.ProcessOwner> processOwners() {
        java.util.List<OwnedWindowProof.ProcessOwner> result = new java.util.ArrayList<>();

        try {
            Object manager =
                    Class.forName("android.app.ActivityManager")
                            .getMethod("getService")
                            .invoke(null);
            Object value =
                    Class.forName("android.app.IActivityManager")
                            .getMethod("getRunningAppProcesses")
                            .invoke(manager);

            if (!(value instanceof java.util.List) || ((java.util.List<?>) value).size() > 1024) {
                return result;
            }

            for (Object entry : (java.util.List<?>) value) {
                android.app.ActivityManager.RunningAppProcessInfo owner =
                        (android.app.ActivityManager.RunningAppProcessInfo) entry;
                result.add(
                        new OwnedWindowProof.ProcessOwner(
                                owner.pid, owner.uid, owner.processName, owner.pkgList));
            }
        } catch (ReflectiveOperationException unavailable) {
            result.clear();
        }

        return result;
    }

    private static JSONObject attached(
            JSONObject selector, boolean[] wanted, long start, String beforeBoot, boolean parallel)
            throws Exception {
        android.view.Display[] found = new android.view.Display[Surfaces.SCREENS.length];
        // An ambiguous secondary display rejects only a sequential read of that screen.
        boolean ambiguousSecondary = resolveDisplays(found, parallel || !wanted[1]);
        android.view.Display[] selected = new android.view.Display[found.length];
        boolean resolved = true;

        for (int slot = 0; slot < found.length; ++slot) {
            selected[slot] = wanted[slot] ? found[slot] : null;
            resolved = resolved && (!wanted[slot] || found[slot] != null);
        }

        if (resolved) {
            phase(GuestPhase.Phase.DISPLAY_RESOLVED);
        }

        java.util.Set<Integer> displays = new java.util.HashSet<>();

        for (android.view.Display display : selected) {
            if (display != null) {
                displays.add(display.getDisplayId());
            }
        }

        // The read displays fence the read; the other displays show nothing that it reports.
        DisplayFence.Sample displayBefore = DISPLAYS.sample(displays);
        java.util.Map<String, ViewServer.Window> windows = VIEW_SERVER.list(DEADLINES.get());
        ViewServer.assignDisplays(windows, ViewServer.metadata(DEADLINES.get()));
        String before = ViewServer.identities(windows, displays);
        java.util.List<OwnedWindowProof.ProcessOwner> processesBefore = processOwners();
        AttachedScope scope =
                new AttachedScope(
                        selector, windows, processesBefore, beforeBoot, displayBefore, parallel);
        JSONArray surfaces =
                parallel
                        ? parallelSurfaces(scope, selected, ambiguousSecondary)
                        : sequentialSurfaces(scope, selected, wanted);
        phase(GuestPhase.Phase.IDENTITY_BEGIN);
        java.util.Map<String, ViewServer.Window> after = VIEW_SERVER.list(DEADLINES.get());
        ViewServer.assignDisplays(after, ViewServer.metadata(DEADLINES.get()));
        check(source.unchanged(before, windows, after, displays, scope.sizes), "window_changed");
        finishWindows(surfaces, windows, after, processOwners());
        phase(GuestPhase.Phase.IDENTITY_END);

        // A second provider can claim the same role without changing the selected display.
        if (selected[1] != null || selected[2] != null) {
            android.view.Display[] current = new android.view.Display[selected.length];
            resolveDisplays(current, true);

            for (int slot = 1; slot < selected.length; ++slot) {
                if (selected[slot] != null) {
                    check(
                            current[slot] != null
                                    && current[slot].getDisplayId()
                                            == selected[slot].getDisplayId(),
                            "display_changed");
                }
            }
        }

        check(DISPLAYS.unchanged(displayBefore), "display_changed");
        check(beforeBoot.equals(boot()), "boot_changed");
        JSONObject result =
                new JSONObject()
                        .put("schema", 1)
                        .put("format", "voyemu.ui.v1")
                        .put("ok", true)
                        .put("observation_id", UUID.randomUUID().toString())
                        .put("boot_id", beforeBoot)
                        .put("observer_epoch", EPOCH)
                        .put("observer_pid", Process.myPid())
                        .put("started_uptime_ms", start)
                        .put("completed_uptime_ms", SystemClock.uptimeMillis())
                        .put("clock_domain", "android_uptime_ms")
                        .put("surfaces", surfaces)
                        .put("atomic_ui_state", false);

        if (parallel) {
            result.put("parallel_surfaces", true);
        }

        return result;
    }

    /**
     * The geometry that a read reports for one display: its real size, rotation, density, name and
     * unique ID; null when the display is gone or cannot be read.
     */
    private static String displayGeometry(int id) {
        try {
            Object displays =
                    Class.forName("android.hardware.display.DisplayManagerGlobal")
                            .getMethod("getInstance")
                            .invoke(null);
            android.view.Display display =
                    (android.view.Display)
                            displays.getClass()
                                    .getMethod("getRealDisplay", int.class)
                                    .invoke(displays, id);

            if (display == null) {
                return null;
            }

            android.graphics.Point size = new android.graphics.Point();
            display.getRealSize(size);
            android.util.DisplayMetrics metrics = new android.util.DisplayMetrics();
            display.getRealMetrics(metrics);

            return size.x
                    + "x"
                    + size.y
                    + ":"
                    + display.getRotation()
                    + ":"
                    + metrics.density
                    + ":"
                    + display.getName()
                    + ":"
                    + uniqueId(display);
        } catch (ReflectiveOperationException error) {
            return null;
        }
    }

    // Display.getUniqueId is hidden; null where the platform does not expose it.
    private static String uniqueId(android.view.Display display) {
        try {
            return (String) display.getClass().getMethod("getUniqueId").invoke(display);
        } catch (ReflectiveOperationException e) {
            return null;
        }
    }

    /**
     * Stores the primary display, the only matching secondary display and the rear display in
     * found; returns whether the secondary display is ambiguous, which only a tolerant read
     * accepts.
     */
    private static boolean resolveDisplays(android.view.Display[] found, boolean tolerant)
            throws Exception {
        Object displays =
                Class.forName("android.hardware.display.DisplayManagerGlobal")
                        .getMethod("getInstance")
                        .invoke(null);
        Class<?> manager = displays.getClass();
        int[] ids = (int[]) manager.getMethod("getDisplayIds").invoke(displays);
        SecondaryDisplay.Selection roles = new SecondaryDisplay.Selection(source);

        for (int id : ids) {
            android.view.Display display =
                    (android.view.Display)
                            manager.getMethod("getRealDisplay", int.class).invoke(displays, id);

            if (display == null) {
                continue;
            }

            int slot = roles.add(Build.VERSION.SDK_INT, id, display.getName(), uniqueId(display));

            if (slot >= 0) {
                found[slot] = roles.ambiguous(slot) ? null : display;
            }
        }

        check(tolerant || !roles.ambiguous(1), "secondary_display_ambiguous");

        return roles.ambiguous(1);
    }

    private static JSONArray parallelSurfaces(
            AttachedScope scope, android.view.Display[] selected, boolean secondaryAmbiguous)
            throws Exception {
        long deadline =
                ParallelSurfaces.workerDeadline(SystemClock.uptimeMillis(), DEADLINES.get());
        GuestPhase.State diagnostic = GuestPhase.state();
        List<ParallelSurfaces.Result<JSONObject>> results =
                ParallelSurfaces.read(
                        SystemClock::uptimeMillis,
                        slot -> {
                            DEADLINES.set(deadline);
                            GuestPhase.use(diagnostic);

                            try {
                                check(
                                        slot == 0 || !secondaryAmbiguous,
                                        "secondary_display_ambiguous");

                                return attachedSurface(scope, slot, selected[slot]);
                            } finally {
                                GuestPhase.end();
                                DEADLINES.remove();
                            }
                        });
        JSONArray surfaces = new JSONArray();

        for (int slot = 0; slot < 2; ++slot) {
            ParallelSurfaces.Result<JSONObject> result = results.get(slot);
            JSONObject surface =
                    result.error == null
                            ? result.value
                            : unavailableSurface(slot, selected[slot], result.error);
            surfaces.put(
                    surface.put("started_uptime_ms", result.started)
                            .put("completed_uptime_ms", result.completed)
                            .put("clock_domain", "android_uptime_ms"));
        }

        return surfaces;
    }

    private static JSONArray sequentialSurfaces(
            AttachedScope scope, android.view.Display[] selected, boolean[] wanted)
            throws Exception {
        JSONArray surfaces = new JSONArray();

        for (int slot = 0; slot < wanted.length; ++slot) {
            if (!wanted[slot]) {
                continue;
            }

            surfaces.put(attachedSurface(scope, slot, selected[slot]));
        }

        return surfaces;
    }

    private static void finishWindows(
            JSONArray surfaces,
            Map<String, ViewServer.Window> before,
            Map<String, ViewServer.Window> after,
            java.util.List<OwnedWindowProof.ProcessOwner> processesAfter)
            throws Exception {
        for (int i = 0; i < surfaces.length(); ++i) {
            JSONObject surface = surfaces.getJSONObject(i);

            JSONArray outputWindows = surface.getJSONArray("windows");
            java.util.Set<String> reported = new java.util.HashSet<>();

            for (int j = 0; j < outputWindows.length(); ++j) {
                JSONObject window = outputWindows.getJSONObject(j);
                reported.add(window.getString("id"));

                if (window.has("verified_binding")
                        && !OwnedWindowProof.process(
                                after.get(window.getString("id")), processesAfter)) {
                    window.remove("verified_binding");
                }
            }

            if (source.strictDisplay() && surface.has("input_blockers")) {
                AttachedJson.finishInput(surface, source, before, after, reported);
            }
        }
    }

    private static JSONObject unavailableSurface(
            int slot, android.view.Display display, Exception error) throws Exception {
        String reason = error.getMessage();

        if (!"display_unavailable".equals(reason)
                && !"secondary_display_ambiguous".equals(reason)
                && !"deadline".equals(reason)) {
            reason = "observer_unavailable";
        }

        return new JSONObject()
                .put("surface", Surfaces.surface(slot))
                .put("screen", Surfaces.SCREENS[slot])
                .put("sdk_display_id", slot)
                .put("display_id", display == null ? JSONObject.NULL : display.getDisplayId())
                .put("scope", "all_attached")
                .put("status", "unavailable")
                .put("reason", reason)
                .put("complete", false)
                .put("enumeration_complete", false)
                .put("metadata_complete", false)
                .put("atomic_ui_state", false)
                .put("nodes", new JSONArray())
                .put("windows", new JSONArray())
                .put("unavailable_windows", new JSONArray())
                .put("window_read_failures", new JSONArray());
    }

    /** Inputs shared by both surfaces of one attached-window observation. */
    private static final class AttachedScope {
        final JSONObject selector;
        final Map<String, ViewServer.Window> windows;
        final List<OwnedWindowProof.ProcessOwner> processesBefore;
        final String beforeBoot;
        final DisplayFence.Sample displayBefore;
        final boolean parallel;
        final Map<Integer, int[]> sizes = new java.util.concurrent.ConcurrentHashMap<>();

        AttachedScope(
                JSONObject selector,
                Map<String, ViewServer.Window> windows,
                List<OwnedWindowProof.ProcessOwner> processesBefore,
                String beforeBoot,
                DisplayFence.Sample displayBefore,
                boolean parallel) {
            this.selector = selector;
            this.windows = windows;
            this.processesBefore = processesBefore;
            this.beforeBoot = beforeBoot;
            this.displayBefore = displayBefore;
            this.parallel = parallel;
        }
    }

    /** Per-surface state accumulated while its attached windows are read. */
    private static final class SurfaceRead {
        final int slot;
        final android.view.Display display;
        final android.graphics.Point size;
        final JSONArray elements = new JSONArray();
        boolean metadataComplete = true;
        boolean selectionComplete = true;
        int matchedCount;
        String dump;
        String partialReason;
        boolean touchBlocked;

        SurfaceRead(int slot, android.view.Display display, android.graphics.Point size) {
            this.slot = slot;
            this.display = display;
            this.size = size;
        }

        /** Records the first limit that cut this screen. */
        void partial(String reason) {
            if (partialReason == null) {
                partialReason = reason;
            }
        }

        /** The observer, the display generation of this read and the display of this surface. */
        String displayEpoch(DisplayFence.Sample displayBefore) {
            return EPOCH
                    + ":"
                    + displayBefore.generation(display.getDisplayId())
                    + ":"
                    + display.getDisplayId()
                    + ":"
                    + size.x
                    + "x"
                    + size.y;
        }
    }

    private static JSONObject attachedSurface(
            AttachedScope scope, int slot, android.view.Display display) throws Exception {
        check(display != null, "display_unavailable");
        android.graphics.Point size = new android.graphics.Point();
        display.getRealSize(size);
        android.util.DisplayMetrics metrics = new android.util.DisplayMetrics();
        display.getRealMetrics(metrics);
        JSONArray outputWindows = new JSONArray(),
                unavailable = new JSONArray(),
                failures = new JSONArray();
        SurfaceRead read = new SurfaceRead(slot, display, size);
        readWindows(scope, read, outputWindows, unavailable, failures);
        JSONObject surface =
                attachedSurfaceResult(scope, read, metrics, failures, unavailable.length())
                        .put("windows", outputWindows)
                        .put("nodes", read.elements)
                        .put("unavailable_windows", unavailable)
                        .put("atomic_ui_state", false)
                        .put(
                                "selection_coverage",
                                read.selectionComplete
                                        ? "known_full_resource_identity"
                                        : "unknown_resource_identity");

        if (scope.selector != null) {
            surface.put("selection", "resource_id_with_tree_context")
                    .put("matched_count", read.matchedCount);
        }

        check(true, "deadline");

        return surface;
    }

    // Reads the topmost visible windows of the screen display until the node limit and records the
    // rest; a window that the screen does not show is left out.
    private static void readWindows(
            AttachedScope scope,
            SurfaceRead read,
            JSONArray outputWindows,
            JSONArray unavailable,
            JSONArray failures)
            throws Exception {
        int inventoryOrdinal = 0, surfaceOrdinal = 0;
        int display = read.display.getDisplayId();

        scope.sizes.put(display, new int[] {read.size.x, read.size.y});
        java.util.List<ViewServer.Window> own = new java.util.ArrayList<>();
        java.util.List<ViewServer.Window> stack = new java.util.ArrayList<>();

        for (ViewServer.Window window : scope.windows.values()) {
            if (window.display == null) {
                // A window of an unknown display that the WindowManager shows is not read.
                if (source.window(window, Integer.MAX_VALUE, Integer.MAX_VALUE)) {
                    unavailable.put(window.hash);
                }
            } else if (window.display == display) {
                ObserverSource.Participation participation =
                        source.participation(window, read.size.x, read.size.y);

                if (participation == ObserverSource.Participation.VISIBLE) {
                    own.add(window);
                }

                if (participation.stacked()) {
                    stack.add(window);
                }
            }
        }

        // Only the windows of this display count, and the topmost ones are read.
        java.util.Set<String> kept = WindowStack.topmost(own, MAX_WINDOWS);

        for (ViewServer.Window window : scope.windows.values()) {
            check(true, "deadline");
            int inventoryIndex = inventoryOrdinal++;

            if (!own.contains(window)) {
                continue;
            }

            if (!kept.contains(window.hash)) {
                unavailable.put(window.hash);
                read.partial("window_limit");
                continue;
            }

            JSONObject w = AttachedJson.window(window);
            // Touch coverage includes windows whose root DUMP has not been read yet.
            read.touchBlocked = WindowStack.cover(window, stack, read.size.x, read.size.y) != null;

            if (read.elements.length() >= MAX_NODES) {
                w.put("read_complete", false)
                        .put("node_count", 0)
                        .put("partial_reason", "node_limit");
                outputWindows.put(w);
                unavailable.put(window.hash);
                read.partial("node_limit");
                continue;
            }

            final int ordinal = scope.parallel ? inventoryIndex : surfaceOrdinal++;
            GuestPhase.markWindow(
                    SystemClock.uptimeMillis(),
                    ordinal,
                    window.hash,
                    window.display,
                    window.type,
                    window.ownerUid);
            long windowReadStarted = SystemClock.uptimeMillis();
            read.dump = null;

            try {
                if (readAttachedWindow(scope, read, window, w, ordinal)) {
                    outputWindows.put(w);
                } else {
                    own.remove(window);
                }
            } catch (Exception error) {
                // checkstyle-allow IllegalCatch: any failed window read becomes a recorded failure
                // An expired deadline ends the whole read instead of failing each later window.
                check(true, "deadline");

                outputWindows.put(w);
                unavailable.put(window.hash);
                failures.put(windowReadFailure(error, window, windowReadStarted, read.dump));
            }
        }

        finishStack(scope, read, own, outputWindows);
    }

    // A filtered root can occur before or after its target in LIST. Do not give it a
    // layer or reveal its ID as the cover of an earlier window.
    private static void finishStack(
            AttachedScope scope,
            SurfaceRead read,
            List<ViewServer.Window> own,
            JSONArray outputWindows)
            throws Exception {
        Map<String, Integer> layers = WindowStack.layers(own);
        java.util.Set<String> covered = new java.util.HashSet<>();

        for (int i = 0; i < outputWindows.length(); ++i) {
            JSONObject result = outputWindows.getJSONObject(i);
            ViewServer.Window window = scope.windows.get(result.getString("id"));
            ViewServer.Window cover = WindowStack.cover(window, own, read.size.x, read.size.y);
            AttachedJson.stack(result, layers.get(window.hash), cover);

            if (cover != null) {
                covered.add(window.hash);
            }
        }

        for (int i = 0; i < read.elements.length(); ++i) {
            JSONObject node = read.elements.getJSONObject(i);

            if (covered.contains(node.getString("window_id"))) {
                node.put("occlusion", "covered_by_window");
            } else {
                node.getJSONArray("unknown_fields").put("occlusion");
            }
        }
    }

    private static JSONObject attachedSurfaceResult(
            AttachedScope scope,
            SurfaceRead read,
            android.util.DisplayMetrics metrics,
            JSONArray failures,
            int unavailable)
            throws Exception {
        boolean complete =
                unavailable == 0
                        && read.metadataComplete
                        && read.selectionComplete
                        && read.partialReason == null;
        JSONObject surface = AttachedJson.surface(Build.VERSION.SDK_INT);

        if (read.partialReason != null) {
            surface.put("partial_reason", read.partialReason);
        }

        return surface.put("surface", Surfaces.surface(read.slot))
                .put("screen", Surfaces.SCREENS[read.slot])
                .put("sdk_display_id", read.slot)
                .put("display_id", read.display.getDisplayId())
                .put("guest_display_id", read.display.getDisplayId())
                .put("display_name", read.display.getName())
                .put("width", read.size.x)
                .put("height", read.size.y)
                .put("density", metrics.density)
                .put("display_epoch", read.displayEpoch(scope.displayBefore))
                .put("scope", "all_attached")
                .put("complete", complete)
                .put("window_read_failures", failures)
                .put("enumeration_complete", unavailable == 0)
                .put("metadata_complete", read.metadataComplete)
                .put("status", complete ? "ok" : "partial");
    }

    private static JSONObject windowReadFailure(
            Exception error, ViewServer.Window window, long started, String dump) throws Exception {
        JSONObject failure =
                new JSONObject(
                                WindowReadDiagnostics.fields(
                                        error, SystemClock.uptimeMillis() - started))
                        .put("window_id", window.hash);

        if (dump != null) {
            failure.put("dump_shape", new JSONObject(WindowReadDiagnostics.dumpShape(dump)));
        }

        return failure;
    }

    // Reads the visible nodes of a window; returns false when its root view is not visible.
    private static boolean readAttachedWindow(
            AttachedScope scope,
            SurfaceRead read,
            ViewServer.Window window,
            JSONObject w,
            int ordinal)
            throws Exception {
        if (WindowReadDiagnostics.unsupportedReason(window.type, window.title) != null) {
            // A wallpaper surface has no views, so its empty tree is complete.
            w.put("read_complete", true).put("node_count", 0).put("view_hierarchy", "none");

            return true;
        }

        GuestPhase.mark(GuestPhase.Phase.DUMP_BEGIN, SystemClock.uptimeMillis(), ordinal);
        ViewServer.Reply reply = VIEW_SERVER.dump(window, DEADLINES.get(), scope.parallel);
        read.dump = reply.text;
        GuestPhase.mark(GuestPhase.Phase.DUMP_END, SystemClock.uptimeMillis(), ordinal);
        // A window over the dump limit keeps the nodes before the cut.
        java.util.List<ViewDump.Node> parsed = source.parse(read.dump, reply.truncated);
        check(true, "deadline");

        if (reply.truncated) {
            // An empty prefix is a failed read. A usable prefix is still a cut even if
            // the visibility filter below drops the entire tree.
            check(!parsed.isEmpty(), "dump_limit");
            read.partial("dump_limit");
        }

        java.util.Map<String, int[]> screenBounds =
                window.transformed
                        ? java.util.Collections.emptyMap()
                        : ViewProperties.bounds(parsed);
        Visibility.Tree tree =
                Visibility.nodes(parsed, screenBounds, window.frame, read.size.x, read.size.y);

        if (!parsed.isEmpty() && tree.nodes.isEmpty()) {
            return false;
        }

        putWindowRead(scope, read, window, w, parsed, tree, reply.truncated);

        return true;
    }

    // Adds the visible nodes of a window that its dump lists and puts what the read covered.
    private static void putWindowRead(
            AttachedScope scope,
            SurfaceRead read,
            ViewServer.Window window,
            JSONObject w,
            java.util.List<ViewDump.Node> parsed,
            Visibility.Tree tree,
            boolean truncated)
            throws Exception {
        int count = addNodes(scope, read, window, tree);
        String cut = truncated ? "dump_limit" : count < tree.nodes.size() ? "node_limit" : null;
        boolean windowMetadataComplete = !parsed.isEmpty() && cut == null;

        for (ViewDump.Node node : tree.nodes) {
            windowMetadataComplete &= BridgeMetadata.privacyKnown(node);
        }

        w.put("read_complete", windowMetadataComplete).put("node_count", count);

        if (cut != null) {
            w.put("partial_reason", cut);
            read.partial(cut);
        }

        if (!parsed.isEmpty()) {
            w.put("root_id", window.hash + ":" + parsed.get(0).identity);
        }

        if (Build.VERSION.SDK_INT == 28
                && windowMetadataComplete
                && OwnedWindowProof.eligible(window)
                && OwnedWindowProof.process(window, scope.processesBefore)) {
            w.put("verified_binding", verifiedBinding(scope, read, window, parsed, count));
        }
    }

    // Adds the visible window nodes up to the node limit of the screen and returns how many it
    // added.
    private static int addNodes(
            AttachedScope scope, SurfaceRead read, ViewServer.Window window, Visibility.Tree tree)
            throws Exception {
        int count = 0;

        for (ViewDump.Node node : tree.nodes) {
            if (read.elements.length() >= MAX_NODES) {
                break;
            }

            ++count;

            if (!BridgeMetadata.privacyKnown(node)) {
                read.metadataComplete = false;
            }

            read.elements.put(
                    attachedNode(
                            scope.selector,
                            read,
                            window,
                            node,
                            tree.screen.get(node.identity),
                            tree.clips.get(node.identity)));
        }

        return count;
    }

    private static JSONObject verifiedBinding(
            AttachedScope scope,
            SurfaceRead read,
            ViewServer.Window window,
            java.util.List<ViewDump.Node> parsed,
            int count)
            throws Exception {
        return new JSONObject()
                .put("schema", 1)
                .put("basis", "api28_wms_process_viewdump_v1")
                .put("boot_id", scope.beforeBoot)
                .put("observer_epoch", EPOCH)
                .put("display_epoch", read.displayEpoch(scope.displayBefore))
                .put("display_id", window.display)
                .put("window_id", window.hash)
                .put("wm_order", window.order)
                .put("wm_order_verified", true)
                .put("session_id", window.sessionId)
                .put("session_pid", window.sessionPid)
                .put("session_uid", window.sessionUid)
                .put("owner_uid", window.ownerUid)
                .put("package", window.ownerPackage)
                .put("process_name", window.ownerPackage)
                .put("window_token", window.token)
                .put("window_client", window.client)
                .put("root_id", window.hash + ":" + parsed.get(0).identity)
                .put("node_count", count)
                .put("read_complete", true)
                .put("process_verified", true)
                .put("current_focus", true)
                .put("touchable", true)
                .put("focusable", true)
                .put("visible", true)
                .put("has_surface", true)
                .put("drawn", true)
                .put("view_visible", true)
                .put("obscured", false);
    }

    private static JSONObject attachedNode(
            JSONObject selector,
            SurfaceRead read,
            ViewServer.Window window,
            ViewDump.Node node,
            int[] screen,
            int[] clip)
            throws Exception {
        String resourceId = BridgeMetadata.resourceId(node);
        boolean bridge = BridgeMetadata.present(node);

        if (selector != null && resourceId == null) {
            read.selectionComplete = false;
        }

        JSONObject n = AttachedJson.node(window, node, read.slot, resourceId, bridge);

        if (screen != null) {
            n.put("bounds", bounds(screen))
                    .put("clipped_bounds", bounds(clip))
                    .put("geometry_basis", "exported_screen_origin_rounded_plus_known_axis_scales")
                    .put(
                            "unknown_fields",
                            new JSONArray()
                                    .put("resource_package")
                                    .put("touchability")
                                    .put("animation_matrix"));
        }

        putPrivacy(n, node, bridge, read);
        AttachedJson.putStates(n, node);
        AttachedJson.putEditor(n, node);
        putVisibility(n, node, clip, read);
        n.put("raw_layout", AttachedJson.rawLayout(node));

        if (screen == null) {
            n.put("geometry_basis", "unknown_transform_or_missing_required_property");
        }

        JSONArray unknown = new JSONArray().put("touchability").put("animation_matrix");

        if (screen == null) {
            unknown.put("screen_bounds");
        }

        if (resourceId == null) {
            unknown.put("resource_package");
        }

        n.put("unknown_fields", unknown);

        if (selector != null) {
            boolean matched =
                    selector.optString("resource_id").equals(resourceId)
                            && (!selector.has("package")
                                    || selector.getString("package").equals(window.ownerPackage));
            n.put("matched", matched);

            if (matched) {
                ++read.matchedCount;
            }
        }

        return n;
    }

    private static void putPrivacy(
            JSONObject n, ViewDump.Node node, boolean bridge, SurfaceRead read) throws Exception {
        JSONObject privacy = new JSONObject();

        for (String key : new String[] {"sensitive", "editable", "password"}) {
            Boolean verdict = bridge ? ViewProperties.bool(node, "voyemu:" + key) : null;
            privacy.put(key, verdict == null ? JSONObject.NULL : verdict);

            if (verdict == null) {
                read.metadataComplete = false;
            }
        }

        Integer inputType = bridge ? ViewProperties.integer(node, "voyemu:input_type") : null;
        privacy.put("input_type", inputType == null ? JSONObject.NULL : inputType);
        String textStatus = bridge ? node.properties.get("voyemu:text_status") : null;
        n.put("privacy", privacy).put("text_status", textStatus == null ? "unknown" : textStatus);

        if (BridgeMetadata.privacyKnown(node) && "none".equals(textStatus)) {
            n.put("text_redacted", false).put("redaction_reason", JSONObject.NULL);
        }
    }

    // A reported node is drawn (see Visibility.nodes) and visible when a part of it is on screen.
    private static void putVisibility(
            JSONObject n, ViewDump.Node node, int[] clip, SurfaceRead read) throws Exception {
        Boolean enabled = ViewProperties.bool(node, "isEnabled()"),
                clickable = ViewProperties.bool(node, "isClickable()");

        n.put("enabled", enabled == null ? JSONObject.NULL : enabled)
                .put("clickable", clickable == null ? JSONObject.NULL : clickable)
                .put("visible", source.visible(clip))
                .put("visible_to_user_basis", "effective_visibility_alpha_size_clip");

        // A node under a window that covers the display takes no tap.
        n.put(
                "actionable_candidate",
                clip != null
                        && !read.touchBlocked
                        && Boolean.TRUE.equals(enabled)
                        && Boolean.TRUE.equals(clickable)
                        && Geometry.actionable(true, true, true, clip));
    }

    private static JSONObject snapshot(JSONObject request) throws Exception {
        long timeout = request.optLong("timeout_ms", 5000);

        check(timeout >= 1 && timeout <= 30000, "timeout_bounds");
        long requestedAt = SystemClock.uptimeMillis();
        long deadline = Math.min(DEADLINES.get(), requestedAt + timeout);
        DEADLINES.set(deadline);
        phase(GuestPhase.Phase.GATE_BEGIN);
        SNAPSHOTS.acquire(deadline, SystemClock::uptimeMillis);
        phase(GuestPhase.Phase.GATE_ACQUIRED);
        sourceDeadline = deadline;

        try {
            JSONObject result = observe(request);
            JSONArray observedSurfaces = result.getJSONArray("surfaces");

            for (int i = 0; i < observedSurfaces.length(); ++i) {
                observedSurfaces
                        .getJSONObject(i)
                        .put(
                                "budget_diagnostic",
                                new JSONObject()
                                        .put("requested_timeout_ms", timeout)
                                        .put(
                                                "effective_timeout_ms",
                                                Math.max(0, deadline - requestedAt)));
            }

            return result;
        } finally {
            sourceDeadline = 0;
            SNAPSHOTS.release();
        }
    }

    private static JSONObject events(JSONObject request) throws Exception {
        connect();
        String op = request.getString("op");
        long now = SystemClock.uptimeMillis();
        SUBSCRIPTIONS.entrySet().removeIf(entry -> entry.getValue() < now);

        if ("events.subscribe".equals(op)) {
            check(SUBSCRIPTIONS.size() < 32, "subscription_limit");
            long armed = JOURNAL.watermark();
            String id = UUID.randomUUID().toString();
            SUBSCRIPTIONS.put(id, now + 60000);
            JSONObject baseline;
            boolean subscribed = false;

            try {
                baseline = snapshot(request);
                subscribed = true;
            } finally {
                if (!subscribed) {
                    SUBSCRIPTIONS.remove(id);
                }
            }

            return new JSONObject()
                    .put("schema", 1)
                    .put("ok", true)
                    .put("ready", !JOURNAL.gap(armed))
                    .put("gap", JOURNAL.gap(armed))
                    .put("subscription_id", id)
                    .put("baseline", baseline)
                    .put("cursor", cursor(armed))
                    .put("closing_cursor", cursor(JOURNAL.watermark()))
                    .put("baseline_atomic", false)
                    .put(
                            "coverage",
                            "accessibility_events_default_display;secondary_view_state_sampled")
                    .put("expires_uptime_ms", now + 60000);
        }

        String id = request.getString("subscription_id");
        check(SUBSCRIPTIONS.containsKey(id), "subscription_expired");

        if ("events.unsubscribe".equals(op)) {
            SUBSCRIPTIONS.remove(id);

            return new JSONObject().put("schema", 1).put("ok", true).put("unsubscribed", true);
        }

        check("events.read".equals(op), "unsupported_operation");
        JSONObject cursor = request.getJSONObject("cursor");
        check(EPOCH.equals(cursor.optString("source_epoch")), "source_restart");
        String decimal = cursor.getString("sequence");
        check(decimal.matches("0|[1-9][0-9]{0,18}"), "cursor_bounds");
        long sequence = Long.parseLong(decimal), wait = request.optLong("timeout_ms", 0);
        check(wait >= 0 && wait <= 30000, "timeout_bounds");
        SUBSCRIPTIONS.put(id, now + 60000);
        check(READERS.tryAcquire(), "event_reader_limit");
        java.util.List<EventJournal.Entry> records;

        try {
            records = JOURNAL.read(sequence, wait);
        } finally {
            READERS.release();
        }

        check(SUBSCRIPTIONS.containsKey(id) && running, "subscription_cancelled");
        JSONArray values = new JSONArray();
        long next = sequence;

        for (EventJournal.Entry entry : records) {
            values.put(
                    new JSONObject(entry.payload)
                            .put("source_seq", Long.toString(entry.sequence))
                            .put("source_epoch", EPOCH)
                            .put("ingest_uptime_ms", entry.time));
            next = entry.sequence;
        }

        return new JSONObject()
                .put("schema", 1)
                .put("ok", true)
                .put("events", values)
                .put("cursor", cursor(next))
                .put("gap", JOURNAL.gap(sequence))
                .put(
                        "coverage",
                        "accessibility_events_default_display;secondary_view_state_sampled");
    }

    private static JSONObject cursor(long sequence) throws Exception {
        return new JSONObject().put("source_epoch", EPOCH).put("sequence", Long.toString(sequence));
    }

    private static void shutdownPhase(String phase) {
        System.err.println("VOYEMU_UI_SHUTDOWN " + phase);
    }

    private static void wakeListener(String socketName) throws java.io.IOException {
        // close() on another thread need not wake a blocking Linux accept().
        // This connects only to our private listener; no request is dispatched.
        try (LocalSocket wake = new LocalSocket()) {
            wake.connect(
                    new android.net.LocalSocketAddress(
                            socketName, android.net.LocalSocketAddress.Namespace.ABSTRACT));
        }
    }

    private static void serve(LocalSocket socket, String auth, String socketName) {
        boolean closeRequested = false;

        try (LocalSocket owned = socket) {
            owned.setSoTimeout(2000);
            DEADLINES.set(SystemClock.uptimeMillis() + 35000);
            JSONObject response;

            try {
                int peer = owned.getPeerCredentials().getUid();
                check(peer == 0 || peer == 2000, "peer_owner");
                JSONObject request =
                        new JSONObject(
                                new String(line(owned.getInputStream()), StandardCharsets.UTF_8));
                check(
                        request.optInt("schema") == 1 && auth.equals(request.optString("auth")),
                        "request_owner");
                owned.setSoTimeout(35000);
                String op = request.optString("op");

                if ("tree".equals(op) || "ui".equals(op)) {
                    GuestPhase.begin(Process.myPid());
                    phase(GuestPhase.Phase.REQUEST_ENTERED);
                    response = snapshot(request);
                } else if (op.startsWith("events.")) {
                    response = events(request);
                } else if ("hello".equals(op)) {
                    connect();
                    response =
                            new JSONObject()
                                    .put("schema", 1)
                                    .put("ok", true)
                                    .put("boot_id", boot())
                                    .put("observer_pid", Process.myPid())
                                    .put("api_level", Build.VERSION.SDK_INT)
                                    .put("observer_epoch", EPOCH)
                                    .put("uptime_ms", SystemClock.uptimeMillis())
                                    .put(
                                            "elapsed_realtime_ns",
                                            Long.toString(SystemClock.elapsedRealtimeNanos()))
                                    .put("nano_time", Long.toString(System.nanoTime()))
                                    .put("persistent", true)
                                    .put("parallel_surfaces", true)
                                    .put("ui_scopes", new JSONArray().put("all_attached"));
                } else if ("close".equals(op)) {
                    response =
                            new JSONObject().put("schema", 1).put("ok", true).put("closed", true);
                    closeRequested = true;
                } else {
                    throw new IllegalArgumentException("unsupported_operation");
                }
            } catch (Exception error) {
                // checkstyle-allow IllegalCatch: every request failure becomes an error response
                String reason = error.getMessage();

                if (reason == null || !reason.matches("[a-z0-9_]{1,80}")) {
                    reason = "observer_unavailable";
                }

                response =
                        new JSONObject()
                                .put("schema", 1)
                                .put("ok", false)
                                .put("reason", reason)
                                .put("error_type", error.getClass().getSimpleName())
                                .put(
                                        "cause_type",
                                        error.getCause() == null
                                                ? ""
                                                : error.getCause().getClass().getSimpleName())
                                .put("failure", new JSONObject(FailureMetadata.fields(error)));
            }

            byte[] bytes = bounded(response);

            phase(GuestPhase.Phase.RESPONSE_WRITE_BEGIN);
            owned.getOutputStream().write(bytes);
            owned.getOutputStream().write(10);
            owned.getOutputStream().flush();
            phase(GuestPhase.Phase.RESPONSE_WRITE_END);

            if (closeRequested) {
                shutdownPhase("close_ack");
            }
        } catch (Exception ignored) {
            // checkstyle-allow IllegalCatch: a connection worker ends with EOF to its owner;
            // never log raw requests or source data.
        } finally {
            if (closeRequested) {
                // Keep accept from starting cleanup until the close response has been attempted.
                running = false;
                JOURNAL.close();

                try {
                    wakeListener(socketName);
                } catch (java.io.IOException ignored) {
                    // Another connection may already have woken the listener.
                }
            }

            GuestPhase.end();
            DEADLINES.remove();
        }
    }

    /**
     * The response bytes within MAX_BYTES: the screens of an observation lose trailing nodes until
     * it fits, and a response that still does not fit becomes an output_limit error, never a
     * connection closed without a reply.
     */
    private static byte[] bounded(JSONObject response) throws Exception {
        byte[] bytes = response.toString().getBytes(StandardCharsets.UTF_8);

        if (bytes.length <= MAX_BYTES) {
            return bytes;
        }

        JSONObject observation =
                response.has("surfaces") ? response : response.optJSONObject("baseline");

        if (observation != null && observation.has("surfaces")) {
            fit(observation, bytes.length);
            bytes = response.toString().getBytes(StandardCharsets.UTF_8);

            if (bytes.length <= MAX_BYTES) {
                return bytes;
            }
        }

        return new JSONObject()
                .put("schema", 1)
                .put("ok", false)
                .put("reason", "output_limit")
                .toString()
                .getBytes(StandardCharsets.UTF_8);
    }

    // Drops the trailing nodes of the screens with the most node bytes until the response fits.
    private static void fit(JSONObject observation, long total) throws Exception {
        JSONArray surfaces = observation.getJSONArray("surfaces");
        int[][] sizes = new int[surfaces.length()][];
        long nodeBytes = 0;

        for (int i = 0; i < surfaces.length(); ++i) {
            JSONArray nodes = surfaces.getJSONObject(i).optJSONArray("nodes");
            sizes[i] = new int[nodes == null ? 0 : nodes.length()];

            for (int j = 0; j < sizes[i].length; ++j) {
                sizes[i][j] = nodes.get(j).toString().getBytes(StandardCharsets.UTF_8).length;
                nodeBytes += sizes[i][j] + 1L;
            }
        }

        int[] keep = OutputBudget.keep(total - nodeBytes, sizes, MAX_BYTES - OUTPUT_SLACK);

        if (keep == null) {
            return;
        }

        for (int i = 0; i < keep.length; ++i) {
            if (keep[i] < sizes[i].length) {
                cut(surfaces.getJSONObject(i), keep[i]);
            }
        }
    }

    // Keeps the leading nodes of a screen and marks the windows that lost nodes.
    private static void cut(JSONObject surface, int keep) throws Exception {
        JSONArray nodes = surface.getJSONArray("nodes"), kept = new JSONArray();
        java.util.Map<String, Integer> counts = new java.util.HashMap<>();
        int matched = 0;

        for (int j = 0; j < keep; ++j) {
            JSONObject node = nodes.getJSONObject(j);
            kept.put(node);
            counts.merge(node.optString("window_id"), 1, Integer::sum);

            if (node.optBoolean("matched")) {
                ++matched;
            }
        }

        JSONArray windows = surface.getJSONArray("windows");

        for (int j = 0; j < windows.length(); ++j) {
            JSONObject window = windows.getJSONObject(j);
            int after = counts.getOrDefault(window.optString("id"), 0);

            if (after < window.optInt("node_count", 0)) {
                window.put("node_count", after)
                        .put("read_complete", false)
                        .put("partial_reason", "output_limit");
                window.remove("verified_binding");
            }
        }

        surface.put("nodes", kept).put("complete", false).put("status", "partial");

        if (!surface.has("partial_reason")) {
            surface.put("partial_reason", "output_limit");
        }

        if (surface.has("matched_count")) {
            surface.put("matched_count", matched);
        }
    }

    private static void startSourceWatchdog() {
        Thread watchdog =
                new Thread(
                        () -> {
                            while (running) {
                                long limit = sourceDeadline;

                                if (limit != 0 && SystemClock.uptimeMillis() > limit + 1000) {
                                    // A halted observer runs no cleanup; a view server left
                                    // running would reject every later observer as foreign.
                                    VIEW_SERVER.releaseBeforeHalt();
                                    Runtime.getRuntime().halt(124);
                                }

                                try {
                                    Thread.sleep(100);
                                } catch (InterruptedException ignored) {
                                    return;
                                }
                            }
                        },
                        "voyemu-ui-source-deadline");

        watchdog.setDaemon(true);
        watchdog.start();
    }

    public static void main(String[] args) throws Exception {
        if ((args.length != 2 && args.length != 3)
                || !args[0].matches("[a-f0-9]{32}")
                || !args[1].matches("[a-f0-9]{32}")
                || (Process.myUid() != 0 && Process.myUid() != 2000)
                || !ObserverPlatform.allowed(
                        Build.VERSION.SDK_INT, args.length == 3 ? args[2] : "")) {
            throw new IllegalArgumentException("owned_api28_observer_required");
        }

        source = ObserverSource.forPlatform(args.length == 3 ? args[2] : "");
        VIEW_SERVER.onInvalidation(type -> {
            try {
                JOURNAL.append(
                        SystemClock.uptimeMillis(),
                        new JSONObject()
                                .put("type", type)
                                .put("coverage", "viewserver_window_and_focus_events")
                                .put("clock_domain", "android_uptime_ms")
                                .toString());
            } catch (JSONException ignored) {
                // The journal records only events that serialize.
            }
        });
        callbacks = new HandlerThread("voyemu-ui-callbacks");
        callbacks.start();
        Object displayManager =
                Class.forName("android.hardware.display.DisplayManagerGlobal")
                        .getMethod("getInstance")
                        .invoke(null);
        android.hardware.display.DisplayManager.DisplayListener displayListener =
                new android.hardware.display.DisplayManager.DisplayListener() {
                    private void changed(int id, String type) {
                        journal(id, type, DISPLAYS.changed(id));
                    }

                    private void journal(int id, String type, long generation) {
                        try {
                            JOURNAL.append(
                                    SystemClock.uptimeMillis(),
                                    new JSONObject()
                                            .put("type", type)
                                            .put("guest_display_id", id)
                                            .put("display_generation", Long.toString(generation))
                                            .put("coverage", "display_lifecycle")
                                            .toString());
                        } catch (JSONException ignored) {
                            // The journal records only events that serialize.
                        }
                    }

                    @Override
                    public void onDisplayAdded(int id) {
                        changed(id, "display_added");
                    }

                    @Override
                    public void onDisplayRemoved(int id) {
                        changed(id, "display_removed");
                    }

                    @Override
                    public void onDisplayChanged(int id) {
                        journal(id, "display_changed", DISPLAYS.updated(id));
                    }
                };
        displayManager
                .getClass()
                .getMethod(
                        "registerDisplayListener",
                        android.hardware.display.DisplayManager.DisplayListener.class,
                        android.os.Handler.class)
                .invoke(
                        displayManager,
                        displayListener,
                        new android.os.Handler(callbacks.getLooper()));

        int[] present =
                (int[]) displayManager.getClass().getMethod("getDisplayIds").invoke(displayManager);

        for (int id : present) {
            DISPLAYS.known(id);
        }

        startSourceWatchdog();
        java.util.concurrent.ThreadPoolExecutor workers =
                new java.util.concurrent.ThreadPoolExecutor(
                        8,
                        8,
                        0,
                        java.util.concurrent.TimeUnit.MILLISECONDS,
                        new java.util.concurrent.ArrayBlockingQueue<Runnable>(8));
        java.util.Set<LocalSocket> sockets = java.util.concurrent.ConcurrentHashMap.newKeySet();
        final String socketName = "voyemu-ui-" + args[0];

        try (LocalServerSocket server = new LocalServerSocket(socketName)) {
            while (running) {
                LocalSocket socket;

                try {
                    socket = server.accept();
                } catch (java.io.IOException error) {
                    if (!running) {
                        break;
                    }

                    throw error;
                }

                if (!running) {
                    socket.close();
                    shutdownPhase("accept_released");
                    break;
                }

                sockets.add(socket);

                try {
                    workers.execute(() -> {
                        try {
                            serve(socket, args[1], socketName);
                        } finally {
                            sockets.remove(socket);
                        }
                    });
                } catch (java.util.concurrent.RejectedExecutionException error) {
                    sockets.remove(socket);
                    socket.close();
                }
            }
        } finally {
            shutdownPhase("cleanup_start");
            running = false;
            JOURNAL.close();
            SUBSCRIPTIONS.clear();

            for (LocalSocket socket : sockets) {
                try {
                    socket.close();
                } catch (java.io.IOException ignored) {
                    // Best-effort close while the server stops.
                }
            }

            workers.shutdownNow();
            workers.awaitTermination(2, java.util.concurrent.TimeUnit.SECONDS);
            shutdownPhase("workers_done");
            displayManager
                    .getClass()
                    .getMethod(
                            "unregisterDisplayListener",
                            android.hardware.display.DisplayManager.DisplayListener.class)
                    .invoke(displayManager, displayListener);
            shutdownPhase("display_listener_done");
            detach();
            shutdownPhase("automation_done");
            VIEW_SERVER.close();
            shutdownPhase("viewserver_done");
            callbacks.quitSafely();
            callbacks.join(1000);
            shutdownPhase("callbacks_done");
        }
    }
}

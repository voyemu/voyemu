package com.voyemu.output;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Display;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.WindowManager;

import java.io.IOException;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeoutException;

/** Both Launcher bars use the application context. Match ownership and window placement by role. */
public final class NavigationOwner {
    private static final String SECOND = "virtual:com.android.emulator.multidisplay:1234562";
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final ThreadPoolExecutor READER = ActivitySnapshot.executor("NavigationReader");
    private static final int PER_ROLE = 8;
    private static final List<Request> MAIN_QUEUE = new ArrayList<>();
    private static final List<Request> SECOND_QUEUE = new ArrayList<>();
    private static final IdentityHashMap<View, Panel> PANELS = new IdentityHashMap<>();
    private static DisplayManager displays;
    private static Request active, replay;

    private NavigationOwner() {}

    private static Display resolve(int slot) {
        if (displays == null) {
            return null;
        }

        Display selected = null;

        try {
            if (slot == 0) {
                return displays.getDisplay(Display.DEFAULT_DISPLAY);
            }

            for (Display display : displays.getDisplays()) {
                String name = display.getName();

                if (display.getDisplayId() > 0
                        && ("Emulator2D".equals(name) || "Emulator 2D Display".equals(name))
                        && SECOND.equals(Display.class.getMethod("getUniqueId").invoke(display))) {
                    if (selected != null) {
                        return null;
                    }

                    selected = display;
                }
            }
        } catch (ReflectiveOperationException | SecurityException unavailable) {
            return null;
        }

        return selected;
    }

    private static void listen(Context context) {
        if (displays != null) {
            return;
        }

        displays = context.getSystemService(DisplayManager.class);

        if (displays == null) {
            return;
        }

        displays.registerDisplayListener(
                new DisplayManager.DisplayListener() {
                    @Override
                    public void onDisplayAdded(int id) {
                        refresh(-1);
                    }

                    @Override
                    public void onDisplayChanged(int id) {
                        refresh(-1);
                    }

                    @Override
                    public void onDisplayRemoved(int id) {
                        refresh(id);
                    }
                },
                MAIN);
    }

    private static List<Request> queue(int slot) {
        return slot == 0 ? MAIN_QUEUE : SECOND_QUEUE;
    }

    // Only one snapshot at a time. Give the opposite role the next turn even if this role
    // needs another read after a stale UI callback. Never overtake a transition within a role.
    private static boolean start(int slot) {
        List<Request> requests = queue(slot);

        while (!requests.isEmpty()) {
            Request next = requests.get(0);

            if (next.live()) {
                active = next;
                next.check();

                return true;
            }

            requests.remove(0);
        }

        return false;
    }

    // The deadline includes queuing, service lookup, Binder, streaming and UI handoff.
    private static final class Request {
        final Object model;
        final String pkg, activity, component;
        final boolean visible;
        final int slot, id;
        final long deadline = SystemClock.elapsedRealtime() + 2000;
        boolean consumed, invalid;
        String candidate;
        Panel restore;

        Request(Object model, String pkg, String activity, boolean visible, int slot, int id) {
            this.model = model;
            this.pkg = pkg;
            this.activity = activity;
            this.visible = visible;
            this.slot = slot;
            this.id = id;
            component = pkg + "/" + activity;
        }

        boolean pending() {
            return !invalid
                    && (restore == null
                            || (PANELS.get(restore.view) == restore && restore.pending == this))
                    && SystemClock.elapsedRealtime() < deadline;
        }

        boolean live() {
            Display display = resolve(slot);

            return display != null && display.getDisplayId() == id && pending();
        }

        // Never merge or replay a callback on a different Launcher instance, even if equal.
        @SuppressWarnings("ReferenceEquality")
        boolean owns(Object instance) {
            return model == instance;
        }

        void enqueue() {
            List<Request> requests = queue(slot);

            requests.removeIf(request -> request != active && !request.pending());
            int size = requests.size();
            Request last = size == 0 ? null : requests.get(size - 1);

            // Collapse only adjacent, unstarted duplicates. A new command must not inherit
            // an earlier command's snapshot, deadline or display validation.
            if (last != null
                    && last != active
                    && last.candidate == null
                    && restore == null
                    && last.restore == null
                    && last.id == id
                    && last.owns(model)
                    && last.visible == visible
                    && last.component.equals(component)) {
                requests.set(size - 1, this);

                return;
            }

            if (size == PER_ROLE && !makeRoom(requests)) {
                return;
            }

            requests.add(this);

            if (active == null) {
                start(slot);
            }
        }

        // The head may already be in flight. Keep it, restores and the last explicit command
        // per component: a type-1 burst from another display is not evidence of ownership.
        private boolean makeRoom(List<Request> requests) {
            int fallback = -1;
            boolean continuing = restore != null || component.equals(requests.get(0).component);

            for (int i = 1; i < requests.size(); i++) {
                Request old = requests.get(i);

                if (old.restore != null) {
                    continuing |= component.equals(old.component);
                    continue;
                }

                if (fallback < 0) {
                    fallback = i;
                }

                for (int j = i + 1; j <= requests.size(); j++) {
                    Request newer = j == requests.size() ? this : requests.get(j);

                    if (newer.restore == null && old.component.equals(newer.component)) {
                        requests.remove(i);

                        return true;
                    }
                }
            }

            // With only distinct commands left, admit a restore or a follow-up to a protected
            // request, not another unverified component.
            if (continuing && fallback >= 0) {
                requests.remove(fallback);

                return true;
            }

            return false;
        }

        void check() {
            READER.execute(() -> {
                ActivitySnapshot.Result snapshot;

                try {
                    snapshot = ActivitySnapshot.read(id, deadline);
                } catch (IOException | TimeoutException | ExecutionException unavailable) {
                    snapshot = null;
                } catch (InterruptedException stopped) {
                    Thread.currentThread().interrupt();
                    snapshot = null;
                }

                final ActivitySnapshot.Result result = snapshot;
                MAIN.post(() -> complete(result));
            });
        }

        boolean matches(String result) {
            if (!live()) {
                return false;
            }

            if (restore != null && !result.equals(restore.owner.candidate)) {
                restore.owner.invalid = true;

                return false;
            }

            return result.startsWith(component + " ")
                    && (candidate == null || candidate.equals(result));
        }

        void complete(ActivitySnapshot.Result result) {
            boolean retry = false;

            if (result != null && matches(result.owner)) {
                // Include streaming, EOF, Binder completion and UI handoff in the same window.
                // A stale confirmation may only pin the record for a fresh read.
                if (SystemClock.elapsedRealtime() - result.observed > 32) {
                    candidate = result.owner;
                    retry = true;
                } else if (candidate == null) {
                    candidate = result.owner;
                    check();

                    return;
                } else if (restore != null) {
                    restore.pending = null;
                    restore.reconcile(false, true);
                } else {
                    apply();
                }
            }

            if (!retry) {
                queue(slot).remove(0);
            }

            active = null;

            if (!start(1 - slot)) {
                start(slot);
            }
        }

        private void apply() {
            try {
                Method handler =
                        model.getClass()
                                .getDeclaredMethod(
                                        slot == 0
                                                ? "handleUpdateMainNavigationBar"
                                                : "handleUpdateSecondNavigationBar",
                                        String.class,
                                        String.class,
                                        boolean.class);
                handler.setAccessible(true);
                replay = this;
                handler.invoke(model, pkg, activity, visible);
            } catch (ReflectiveOperationException failure) {
                throw new IllegalStateException("Launcher navigation callback", failure);
            } finally {
                replay = null;
            }
        }
    }

    private static String request(
            Context context, Object model, String pkg, String activity, boolean visible, int slot) {
        if (replay != null
                && !replay.consumed
                && replay.owns(model)
                && replay.slot == slot
                && replay.visible == visible
                && replay.pkg.equals(pkg)
                && replay.activity.equals(activity)) {
            replay.consumed = true;

            return replay.component;
        }

        if (context == null || pkg == null || activity == null || activity.isEmpty()) {
            return null;
        }

        listen(context);
        Display display = resolve(slot);

        if (display != null) {
            new Request(model, pkg, activity, visible, slot, display.getDisplayId()).enqueue();
        }

        return null;
    }

    public static String main(
            Context context, Object model, String pkg, String activity, boolean visible) {
        return request(context, model, pkg, activity, visible, 0);
    }

    public static String second(
            Context context, Object model, String pkg, String activity, boolean visible) {
        return request(context, model, pkg, activity, visible, 1);
    }

    private static int slot(View view, ViewGroup.LayoutParams params) {
        if (!(params instanceof WindowManager.LayoutParams)
                || !"com.qinggan.app.launcher".equals(view.getContext().getPackageName())) {
            return -1;
        }

        WindowManager.LayoutParams p = (WindowManager.LayoutParams) params;

        if (p.type != 2110) {
            return -1;
        }

        String title = String.valueOf(p.getTitle());

        if (p.memoryType == 1 && "MainScreenNavigationBar".equals(title)) {
            return 0;
        }

        if (p.memoryType == 2 && "SecondScreenNavigationBar".equals(title)) {
            return 1;
        }

        return -1;
    }

    private static final class Panel {
        final View view;
        final int slot;
        ViewGroup.LayoutParams params;
        WindowManager manager;
        int id = -1;

        Panel(View view, int slot) {
            this.view = view;
            this.slot = slot;
        }

        void detach() {
            if (manager != null) {
                try {
                    manager.removeViewImmediate(view);
                } catch (IllegalArgumentException alreadyGone) {
                    /* Display removal detached it first. */
                }

                manager = null;
                id = -1;
            }
        }

        Request owner, pending;

        void layout(ViewGroup.LayoutParams params) {
            this.params = params;
            boolean verified = replay != null && replay.visible && replay.slot == slot;

            if (verified) {
                owner = replay;
                pending = null;
            }

            reconcile(true, verified);
        }

        void reconcile(boolean update, boolean verified) {
            Display target = slot(view, params) == slot ? resolve(slot) : null;

            if (manager != null
                    && (target == null
                            || target.getDisplayId() != id
                            || view.getParent() == null)) {
                detach();
            }

            if (target == null) {
                return;
            }

            // A display replacement or animation re-add is not permission to replay the old
            // command into another activity. A dismiss while detached cancels this check.
            if (manager == null && owner != null && !verified) {
                if (!owner.invalid
                        && (pending == null || !pending.live() || !queue(slot).contains(pending))) {
                    pending =
                            new Request(
                                    owner.model,
                                    owner.pkg,
                                    owner.activity,
                                    true,
                                    slot,
                                    target.getDisplayId());
                    pending.restore = this;
                    pending.enqueue();
                }

                return;
            }

            try {
                if (manager == null) {
                    Context context = view.getContext().createDisplayContext(target);
                    WindowManager selected =
                            (WindowManager) context.getSystemService(Context.WINDOW_SERVICE);
                    selected.addView(view, params);
                    manager = selected;
                    id = target.getDisplayId();
                } else if (update) {
                    manager.updateViewLayout(view, params);
                }
            } catch (WindowManager.InvalidDisplayException lost) {
                detach();
            }
        }
    }

    private static void refresh(int removed) {
        // Invalidate even a transient loss of the unique role before a queued result arrives.
        for (int slot = 0; slot < 2; slot++) {
            Display current = resolve(slot);

            for (Request request : queue(slot)) {
                if (request.id == removed
                        || current == null
                        || current.getDisplayId() != request.id) {
                    request.invalid = true;
                }
            }
        }

        for (Panel panel : new ArrayList<>(PANELS.values())) {
            if (panel.id == removed) {
                panel.detach();
            }

            panel.reconcile(false, false);
        }
    }

    // These hooks replace only the seven WindowManager calls in NavigationBar and its
    // animators. Never fall back to the application WindowManager for a missing role.
    public static void addView(WindowManager original, View view, ViewGroup.LayoutParams params) {
        Panel panel = PANELS.get(view);

        if (panel == null) {
            int slot = slot(view, params);

            if (slot < 0) {
                return;
            }

            listen(view.getContext());
            panel = new Panel(view, slot);
            PANELS.put(view, panel);
        }

        panel.layout(params);
    }

    public static void updateViewLayout(
            WindowManager original, View view, ViewGroup.LayoutParams params) {
        Panel panel = PANELS.get(view);

        if (panel != null) {
            panel.layout(params);
        }
    }

    public static void removeView(WindowManager original, View view) {
        Panel panel = PANELS.remove(view);

        if (panel != null) {
            panel.detach();
        }
    }

    // OEM dismiss and the end listener skip removeView when the display has already gone.
    public static ViewParent dismissParent(View view) {
        ViewParent parent = view.getParent();

        if (parent == null) {
            removeView(null, view);
        }

        return parent;
    }
}

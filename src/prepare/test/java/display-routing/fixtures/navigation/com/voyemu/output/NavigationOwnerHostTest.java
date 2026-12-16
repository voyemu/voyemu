package com.voyemu.output;

import android.content.Context;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.view.Display;
import android.view.View;
import android.view.WindowManager;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

public final class NavigationOwnerHostTest {
    static final Context APP = new Context("com.qinggan.app.launcher", 0);
    static final String SECOND = "virtual:com.android.emulator.multidisplay:1234562";
    static final String REAR = "virtual:com.android.emulator.multidisplay:1234563";
    static final String FOOTER =
            "  ResumedActivity: ActivityRecord{999 u0 rear/.Home t99}\n\n"
                    + "  ActivityStackSupervisor state:\n"
                    + "    topDisplayFocusedStack=2\n";
    static final String HEADER = "ACTIVITY MANAGER ACTIVITIES (dumpsys activity activities)\n";
    private static final String RIGHT = resumed(17, "player/.Video");
    private static final String FULL =
            HEADER + resumed(1, "rear/.Home") + RIGHT + resumed(0, "home/.Main") + FOOTER;
    private static final Thread UI = Thread.currentThread();
    private final List<String> applied = new ArrayList<>();

    static String resumed(int display, String component) {
        String record =
                "ActivityRecord{123abc u0 "
                        + (component.startsWith("home/") ? "home/.Alias" : component)
                        + " t13}";

        return "Display #"
                + display
                + " (activities from top to bottom):\n    mResumedActivity: "
                + record
                + "\n      * Hist #0: "
                + record
                + "\n          app=ProcessRecord{b13 1420:home/1000}\n          mActivityComponent="
                + component
                + "\n          state=RESUMED stopped=false delayedResume=false\n";
    }

    static void check(boolean ok, String message) {
        if (!ok) {
            throw new AssertionError(message);
        }
    }

    static Display display(int id, String unique) {
        Display display = new Display(id, "Emulator 2D Display");

        display.uniqueId = unique;
        Context.DISPLAYS.add(display);

        return display;
    }

    static void serve(String dump) {
        ServiceManager.service =
                (fd, args) -> {
                    check(Arrays.equals(args, new String[] {"-a", "activities"}), "wrong dump");
                    ParcelFileDescriptor.write(fd, dump.getBytes(StandardCharsets.UTF_8));
                };
    }

    private static void snapshot(int id, String dump, String expected) throws Exception {
        serve(dump);
        var result = ActivitySnapshot.read(id, SystemClock.elapsedRealtime() + 2000);
        String actual = result == null ? null : result.owner;
        check(
                expected == null
                        ? actual == null
                        : actual != null && actual.startsWith(expected + " "),
                "unexpected owner: " + actual);
        check(ParcelFileDescriptor.OPEN.isEmpty(), "leaked descriptor");
    }

    private static void records() throws Exception {
        snapshot(0, FULL, "home/home.Main");
        snapshot(17, FULL, "player/player.Video");
        snapshot(17, HEADER + RIGHT, null);
        snapshot(17, FULL.substring(HEADER.length()), null);
        snapshot(
                17,
                HEADER + RIGHT + "  ResumedActivity: ActivityRecord{999 u0 rear/.Home t99}\n",
                null);
        var late = new CountDownLatch(1);
        ServiceManager.service =
                (fd, args) -> {
                    ParcelFileDescriptor.write(fd, FULL.getBytes(StandardCharsets.UTF_8));
                    late.await(2, TimeUnit.SECONDS);
                };

        try {
            ActivitySnapshot.read(17, SystemClock.elapsedRealtime() + 150);
            throw new AssertionError("accepted a dump without EOF");
        } catch (IOException expired) {
            check(ParcelFileDescriptor.OPEN.isEmpty(), "deadline leaked a descriptor");
        } finally {
            late.countDown();
        }

        snapshot(17, FULL.replace(" t13}", " t13 f}"), null);
        snapshot(17, FULL.replace("RESUMED", "PAUSED"), null);
        snapshot(17, FULL.replace("app=ProcessRecord{b13 1420:home/1000}", "app=null"), null);
        snapshot(
                17,
                FULL.replace("Hist #0: ActivityRecord{123abc", "Hist #0: ActivityRecord{999"),
                null);
        snapshot(17, FULL.replace(RIGHT, RIGHT + RIGHT), null);
        snapshot(
                17,
                FULL.replace(
                        RIGHT,
                        RIGHT + "    mResumedActivity: ActivityRecord{456 u0 home/.Main t2}\n"),
                null);
        snapshot(17, FULL.replace("player/.Video", "player/."), null);
        snapshot(17, FULL.replace(RIGHT, ""), null);
        ServiceManager.service =
                (fd, args) -> {
                    ParcelFileDescriptor.write(fd, FULL.getBytes(StandardCharsets.UTF_8));
                    throw new IOException("remote failed after writing");
                };

        try {
            ActivitySnapshot.read(17, SystemClock.elapsedRealtime() + 1000);
            throw new AssertionError("accepted failed dump");
        } catch (java.util.concurrent.ExecutionException expected) {
            check(expected.getCause() instanceof IOException, "binder failure");
        }
    }

    private void handleUpdateSecondNavigationBar(String pkg, String activity, boolean visible) {
        check(Thread.currentThread() == UI, "off UI replay");
        String owner = NavigationOwner.second(APP, this, pkg, activity, visible);

        if (owner != null) {
            check(owner.equals("player/player.Video"), "wrong replay");
            applied.add("right:" + visible);
        }
    }

    private void handleUpdateMainNavigationBar(String pkg, String activity, boolean visible) {
        String owner = NavigationOwner.main(APP, this, pkg, activity, visible);

        if (owner != null) {
            check(owner.equals("home/home.Main"), "wrong replay");
            applied.add("main:" + visible);
        }
    }

    private void send(boolean visible) {
        handleUpdateSecondNavigationBar("player", "player.Video", visible);
    }

    private void queued(boolean stale) throws Exception {
        SystemClock.fix(1000L);
        byte[] longDump =
                (HEADER + "        other history detail\n".repeat(48000) + FULL)
                        .getBytes(StandardCharsets.UTF_8);
        var entered = new CountDownLatch(1);
        var release = new CountDownLatch(1);

        ServiceManager.service =
                (fd, args) -> {
                    entered.countDown();
                    check(release.await(1, TimeUnit.SECONDS), "UI blocked on Binder");
                    ParcelFileDescriptor.write(fd, longDump);
                };
        send(true);
        check(entered.await(1, TimeUnit.SECONDS), "no dump");
        handleUpdateMainNavigationBar("home", "home.Main", true);
        send(false);
        check(applied.isEmpty(), "premature callback");
        release.countDown();
        Runnable first = Handler.take();
        serve(FULL);

        // At 32 ms the first snapshot is fresh. At 33 ms the product pins its owner
        // and hands the turn to main, preserving transition order within each role.
        SystemClock.advance(stale ? 33 : 32);

        first.run();

        for (int i = 0; i < 5; i++) {
            Handler.next();
        }

        check(
                applied.equals(
                        stale
                                ? List.of("main:true", "right:true", "right:false")
                                : List.of("right:true", "main:true", "right:false")),
                (stale ? "stale first snapshot: " : "fresh first snapshot: ") + applied);
        check(
                ParcelFileDescriptor.OPEN.isEmpty() && Handler.JOBS.isEmpty(),
                "queued callback or descriptor left behind");
        applied.clear();
    }

    private void queue() throws Exception {
        try {
            queueTransitions();
        } finally {
            SystemClock.release();
        }
    }

    private void queueTransitions() throws Exception {
        queued(false);
        queued(true);
        SystemClock.fix(1000L);
        send(true);
        Handler.next();
        // A queued main-thread result is no longer fresh after a Looper stall.
        Runnable stalled = Handler.JOBS.poll(1, TimeUnit.SECONDS);
        check(stalled != null, "missing recheck");
        SystemClock.advance(33);
        serve(FULL.replace("player/.Video", "player/.Other"));
        stalled.run();
        Handler.next();
        check(applied.isEmpty(), "stale replay");
        AtomicInteger count = new AtomicInteger();
        ServiceManager.service =
                (fd, args) ->
                        ParcelFileDescriptor.write(
                                fd,
                                (count.incrementAndGet() == 1
                                                ? FULL
                                                : FULL.replace("123abc", "4321"))
                                        .getBytes(StandardCharsets.UTF_8));
        send(true);
        Handler.next();
        Handler.next();
        check(applied.isEmpty(), "same component, new activity");
        serve(FULL);
        send(true);
        Context.DISPLAYS.remove(17);
        Handler.next();
        check(applied.isEmpty(), "display disappeared");
        send(true);
        display(17, SECOND);
        send(true);
        Handler.next();
        Context.DISPLAYS.remove(17);
        display(17, SECOND);
        Handler.next();
        check(applied.isEmpty(), "reused display id");
        send(true);
        Handler.next();
        Display right = Context.DISPLAYS.getDisplay(17);
        right.uniqueId = null;
        Context.DISPLAYS.changed(17);
        right.uniqueId = SECOND;
        Context.DISPLAYS.changed(17);
        Handler.next();
        check(applied.isEmpty(), "role lost between snapshots");
        display(18, SECOND);
        send(true);
        Context.DISPLAYS.remove(18);
        check(Handler.JOBS.isEmpty(), "ambiguous display");
        handleUpdateSecondNavigationBar("home", "home.Main", true);
        Handler.next();
        handleUpdateSecondNavigationBar("player", null, true);
        check(applied.isEmpty(), "foreign or missing owner");
    }

    private void pressure() throws Exception {
        serve(FULL);
        send(true);
        Handler.next();
        handleUpdateMainNavigationBar("home", "home.Main", true);
        Handler.delayed();
        Handler.next();
        Handler.next();
        check(applied.equals(List.of("main:true")), "stale handoff blocked main: " + applied);
        Handler.delayed();
        Runnable late = Handler.take();
        serve(FULL.replace("123abc", "4321"));
        Thread.sleep(50);
        late.run();
        Handler.next();
        check(applied.equals(List.of("main:true")), "retry crossed activity instances");
        applied.clear();
        serve(FULL);
        send(true);
        Handler.next();
        Handler.delayed();
        Handler.delayed();
        Context.DISPLAYS.remove(17);
        display(17, SECOND);
        Handler.next();
        check(applied.isEmpty(), "retry crossed display generations");

        // The first eight commands end with show. Dropping the tail would lose both hides.
        for (int i = 0; i < 129; i++) {
            send(i % 2 != 0);
            handleUpdateMainNavigationBar("home", "home.Main", i % 2 != 0);
        }

        var expected = new ArrayList<String>();

        // Each role keeps its head and last seven transitions, served in alternating turns.
        for (boolean visible : List.of(false, false, true, false, true, false, true, false)) {
            expected.add("right:" + visible);
            expected.add("main:" + visible);
            Handler.next();
            Handler.next();
            Handler.next();
            Handler.next();
        }

        check(applied.equals(expected), "unfair service or lost transitions: " + applied);
        applied.clear();
        send(true);
        send(true);
        send(true);
        send(false);
        send(true);
        send(false);

        for (int i = 0; i < 10; i++) {
            Handler.next();
        }

        check(
                applied.equals(
                        List.of(
                                "right:true",
                                "right:true",
                                "right:false",
                                "right:true",
                                "right:false")),
                "merged a show/hide boundary: " + applied);
        applied.clear();
    }

    private void streamedConfirmation() throws Exception {
        var calls = new AtomicInteger();
        int split = FULL.indexOf("player/.Video");

        ServiceManager.service =
                (fd, args) -> {
                    if (calls.incrementAndGet() == 2) {
                        // Only part of mResumedActivity fits in the first chunk. Neither the
                        // rest of the record nor a successful EOF renews its observation time.
                        ParcelFileDescriptor.write(
                                fd, FULL.substring(0, split).getBytes(StandardCharsets.UTF_8));
                        serve(FULL.replace("123abc", "4321"));
                        Thread.sleep(150);
                        ParcelFileDescriptor.write(
                                fd, FULL.substring(split).getBytes(StandardCharsets.UTF_8));
                    } else {
                        ParcelFileDescriptor.write(fd, FULL.getBytes(StandardCharsets.UTF_8));
                    }
                };
        send(true);
        Handler.next();
        Handler.next();
        check(applied.isEmpty(), "stale partial confirmation");
        Handler.next();
        check(
                applied.isEmpty() && ParcelFileDescriptor.OPEN.isEmpty(),
                "changed record after partial dump");
        serve(FULL);
    }

    private void stalledUi() throws Exception {
        long start = SystemClock.elapsedRealtime();

        send(true);
        Handler.next();
        int attempts = 0;
        long elapsed = 0;

        while (attempts < 41) {
            Runnable job = Handler.JOBS.poll(500, TimeUnit.MILLISECONDS);

            if (job == null) {
                break;
            }

            Thread.sleep(50);
            job.run();
            elapsed = SystemClock.elapsedRealtime() - start;
            attempts++;
        }

        check(
                attempts > 2
                        && attempts <= 40
                        && elapsed >= 1950
                        && elapsed < 2600
                        && applied.isEmpty()
                        && Handler.JOBS.isEmpty()
                        && ParcelFileDescriptor.OPEN.isEmpty(),
                "stale UI callback accepted or wrong deadline: "
                        + attempts
                        + " in "
                        + elapsed
                        + "ms");
        System.out.println(
                "Stalled UI: " + attempts + " late callbacks in " + elapsed + "ms; none applied");
    }

    private void timeout() throws Exception {
        var entered = new CountDownLatch(1);
        var release = new CountDownLatch(1);
        var calls = new AtomicInteger();

        ServiceManager.service =
                (fd, args) -> {
                    calls.incrementAndGet();
                    entered.countDown();

                    // Model a Binder call that stays blocked even when Future.cancel interrupts it.
                    for (; ; ) {
                        try {
                            release.await(4, TimeUnit.SECONDS);

                            return;
                        } catch (InterruptedException ignored) {
                        }
                    }
                };
        long start = SystemClock.elapsedRealtime();
        send(true);
        check(entered.await(1, TimeUnit.SECONDS), "slow Binder never started");

        for (int i = 0; i < 128; i++) {
            send(false);
            handleUpdateMainNavigationBar("home", "home.Main", i % 2 == 0);
        }

        Handler.next();
        check(
                SystemClock.elapsedRealtime() - start < 2700
                        && applied.isEmpty()
                        && calls.get() == 1,
                "unbounded dump or stale result");
        release.countDown();
        long limit = SystemClock.elapsedRealtime() + 2000;

        while (SystemClock.elapsedRealtime() < limit) {
            while (!Handler.JOBS.isEmpty()) {
                Handler.next();
            }

            if (Thread.getAllStackTraces().keySet().stream()
                    .noneMatch(t -> t.getName().startsWith("Navigation"))) {
                break;
            }

            Thread.sleep(10);
        }

        check(
                Thread.getAllStackTraces().keySet().stream()
                        .noneMatch(t -> t.getName().startsWith("Navigation")),
                "orphan worker");
        check(
                ParcelFileDescriptor.OPEN.isEmpty() && applied.isEmpty() && Handler.JOBS.isEmpty(),
                "late callback/descriptor");
        serve(FULL);
        send(true);
        Handler.next();
        Handler.next();
        check(applied.equals(List.of("right:true")), "recovery failed");
    }

    private static void windows() {
        var wm = APP.getSystemService(WindowManager.class);
        View v = new View(APP);
        var p = new WindowManager.LayoutParams();

        p.type = 2110;
        p.setTitle("SecondScreenNavigationBar");
        p.memoryType = 1;
        NavigationOwner.addView(wm, v, p);
        check(v.parent == null, "mixed memoryType");
        p.memoryType = 2;
        NavigationOwner.addView(wm, v, p);
        check(v.parent.id == 17, "right manager");
        display(19, SECOND);
        check(v.parent == null, "ambiguous placement");
        Context.DISPLAYS.remove(19);
        check(v.parent.id == 17, "restore");
        p.memoryType = 3;
        NavigationOwner.updateViewLayout(wm, v, p);
        check(v.parent == null, "mixed update");
        p.memoryType = 2;
        NavigationOwner.addView(wm, v, p);
        v.parent = null;
        NavigationOwner.addView(wm, v, p);
        check(v.parent.id == 17, "detached re-add");
        Context.DISPLAYS.remove(17);
        NavigationOwner.dismissParent(v);
        display(20, SECOND);
        check(v.parent == null, "late restore after dismiss");
        check(
                WindowManager.EVENTS.stream()
                        .noneMatch(e -> e.contains(":0:") || e.contains(":1:")),
                "misrouted panel");
    }

    public static void main(String[] args) throws Exception {
        Context.DISPLAYS.add(new Display(0, "Built-in Screen"));
        display(1, REAR);
        display(17, SECOND);
        records();
        var test = new NavigationOwnerHostTest();
        test.queue();
        test.pressure();
        test.streamedConfirmation();
        test.stalledUi();
        test.timeout();
        windows();
        System.out.println(
                "Navigation PASS: real pipes, long/slow and truncated dumps, UI handoff, FIFO,"
                        + " expiry, owner change, cleanup, display lifecycle");
    }
}

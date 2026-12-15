package com.voyemu.output;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;

public class HiboardRouterHostTest {
    static void check(boolean b, String s) {
        if (!b) {
            throw new AssertionError(s);
        }
    }

    static WindowManager.LayoutParams params(String title, int memory) {
        var p = new WindowManager.LayoutParams();

        p.type = 2106;
        p.memoryType = memory;
        p.setTitle(title);

        return p;
    }

    static final String[]
            PRIMARY =
                    {
                        "HiboardBar", "HiboardDelegate", "VehicleHiBoardBarNew",
                        "VehicleHiBoardBarNewOTA", "VehicleHiboardDelegate", "DimView"
                    },
            SECONDARY =
                    {
                        "SecondHiboardBar",
                        "SecondHiboardDelegate",
                        "SecondVehicleHiboardBar",
                        "SecondDimView"
                    };

    public static void main(String[] a) {
        Context c = new Context("com.qinggan.app.hiboard", 0);
        var dm = Context.DISPLAYS;

        dm.add(new Display(0, "Built-in Screen"));
        var original = (WindowManager) c.getSystemService(Context.WINDOW_SERVICE);
        checkSourceTuples(c);

        View edge = new View(c), body = new View(c), dim = new View(c), cancelled = new View(c);
        Display screen = new Display(7, "Emulator 2D Display");
        var wm7 = checkDelayedAttach(original, edge, body, dim, cancelled, screen);
        var wm9 = checkDisplayChanges(original, edge, body, dim, wm7, screen);
        checkTitleChanges(original, body, wm9);
        checkMemoryChange(c, original, wm9);
        checkPanelIsolation(c, original, wm9);
        checkWorkerRemoval(original, edge, dim, wm9);
        checkRestoreOrder(c, original, wm9);

        for (boolean update : new boolean[] {false, true}) {
            checkMixedRestore(c, original, wm9, 1, update);
            checkMixedRestore(c, original, wm9, 2, update);
        }

        for (int memory : new int[] {1, 2}) {
            for (Recovery recovery : Recovery.values()) {
                checkPrefix(c, original, wm9, memory, recovery);
            }
        }

        checkPassthrough(c, original);

        check(
                original.attached.isEmpty() && wm7.attached.isEmpty() && wm9.attached.isEmpty(),
                "every own and passthrough view removed");
        System.out.println(
                "Hiboard lifecycle PASS: exact source tuples, delayed edge/body/dim, same args,"
                        + " duplicate, ambiguity, geometry, recreate, changed title/memory,"
                        + " removeImmediate, worker thread, foreign passthrough");
    }

    static void checkSourceTuples(Context c) {
        for (String title : PRIMARY) {
            check(
                    HiboardRouter.target(c.owner, 2106, title, 1) == 0,
                    "primary source tuple " + title);
        }

        for (String title : SECONDARY) {
            check(
                    HiboardRouter.target(c.owner, 2106, title, 2) == 1,
                    "secondary source tuple " + title);
        }

        for (String title : PRIMARY) {
            check(
                    HiboardRouter.target(c.owner, 2106, title, 2) == -1,
                    "primary title cannot migrate on memory alone");
        }

        for (String title : SECONDARY) {
            check(
                    HiboardRouter.target(c.owner, 2106, title, 1) == -1,
                    "secondary title cannot migrate on memory alone");
        }
    }

    static WindowManager checkDelayedAttach(
            WindowManager original,
            View edge,
            View body,
            View dim,
            View cancelled,
            Display screen) {
        var dm = Context.DISPLAYS;
        var pe = params("SecondVehicleHiboardBar", 2);
        var pb = params("SecondVehicleHiboardBar", 2);
        var pd = params("SecondDimView", 2);

        HiboardRouter.addView(original, edge, pe);
        HiboardRouter.addView(original, body, pb);
        HiboardRouter.addView(original, dim, pd);
        HiboardRouter.addView(original, cancelled, pd);
        HiboardRouter.removeViewImmediate(original, cancelled);
        check(
                edge.parent == null
                        && body.parent == null
                        && dim.parent == null
                        && original.adds == 0,
                "all delayed secondary windows wait without primary fallback");

        var next = params("SecondVehicleHiboardBar", 2);
        next.x = -419;
        next.y = -7;
        next.flags = 0x60028;
        next.width = 826;
        next.height = -1;
        next.dimAmount = 0.73f;
        HiboardRouter.updateViewLayout(original, body, next);

        dm.add(screen);
        var wm7 = Context.MANAGERS.get(7);
        check(
                edge.parent == wm7
                        && body.parent == wm7
                        && dim.parent == wm7
                        && cancelled.parent == null,
                "edge, original body and dim attach together; removed pending entry stays removed");
        check(
                wm7.attached.get(body) == next
                        && next.x == -419
                        && next.y == -7
                        && next.width == 826
                        && next.height == -1
                        && next.flags == 0x60028
                        && next.gravity == 8388627
                        && next.format == -3
                        && next.dimAmount == 0.73f
                        && next.memoryType == 2,
                "exact original object and every input/layout field preserved");
        HiboardRouter.addView(original, body, next);
        check(wm7.adds == 3 && wm7.updates == 1, "same view duplicate add updates once");

        return wm7;
    }

    static WindowManager checkDisplayChanges(
            WindowManager original,
            View edge,
            View body,
            View dim,
            WindowManager wm7,
            Display screen) {
        var dm = Context.DISPLAYS;
        var moved = params("SecondVehicleHiboardBar", 2);

        moved.x = -200;
        HiboardRouter.updateViewLayout(original, body, moved);
        check(
                wm7.attached.get(body) == moved && wm7.updates == 2,
                "animation update stays on actual secondary manager");

        dm.add(new Display(8, "Emulator2D"));
        check(
                edge.parent == null && body.parent == null && dim.parent == null,
                "ambiguity detaches all own secondary windows");
        dm.remove(8);
        check(body.parent == wm7, "unique display reattaches");

        screen.name = "Emulator2D spoof";
        dm.changed(7);
        check(body.parent == null, "suffix spoof rejected");
        screen.name = "Emulator2D";
        screen.width = 1280;
        dm.changed(7);
        check(body.parent == null, "wrong size rejected");
        screen.width = 1920;
        screen.density = 240;
        dm.changed(7);
        check(body.parent == null, "wrong density rejected");
        screen.density = 160;
        dm.changed(7);
        check(body.parent == wm7, "restored exact display reattaches");

        wm7.platformDisplayRemoval();
        dm.remove(7);
        check(body.parent == null, "platform already detached removed display");
        dm.add(new Display(9, "Emulator2D"));
        var wm9 = Context.MANAGERS.get(9);
        check(
                body.parent == wm9 && wm9.attached.get(body) == moved,
                "new actual display id rebinds same args");

        return wm9;
    }

    static void checkTitleChanges(WindowManager original, View body, WindowManager wm9) {
        var dm = Context.DISPLAYS;
        var primary = params("HiboardBar", 1);

        HiboardRouter.updateViewLayout(original, body, primary);
        check(
                body.parent == original && original.attached.get(body) == primary,
                "changed recognized title and memory re-evaluate slot");
        HiboardRouter.updateViewLayout(original, body, params("SecondVehicleHiboardBar", 2));
        check(body.parent == wm9, "slot can rebind secondary");
        var foreign = params("UnrelatedTitle", 2);
        HiboardRouter.updateViewLayout(original, body, foreign);
        check(
                body.parent == original && original.attached.get(body) == foreign,
                "changed unrecognized title leaves routing with original args");
        dm.changed(9);
        check(body.parent == original, "foreign title cannot resurrect route");
        HiboardRouter.removeView(original, body);
    }

    static void checkMemoryChange(Context c, WindowManager original, WindowManager wm9) {
        var dm = Context.DISPLAYS;
        View memory = new View(c);
        var memoryParams = params("SecondDimView", 2);

        HiboardRouter.addView(original, memory, memoryParams);
        memoryParams.memoryType = 1;
        HiboardRouter.updateViewLayout(original, memory, memoryParams);
        check(
                memory.parent == null,
                "tracked known title with wrong memory detaches without primary fallback");
        dm.add(new Display(10, "Emulator 2D Display"));
        check(memory.parent == null, "wrong memory stays detached with ambiguous secondary");
        memoryParams.memoryType = 2;
        HiboardRouter.updateViewLayout(original, memory, memoryParams);
        check(memory.parent == null, "corrected secondary tuple still rejects ambiguity");
        dm.remove(10);
        check(memory.parent == wm9, "corrected tuple reattaches when display becomes unique");
        HiboardRouter.removeViewImmediate(original, memory);
    }

    static void checkWorkerRemoval(WindowManager original, View edge, View dim, WindowManager wm9) {
        var dm = Context.DISPLAYS;

        Looper.main = false;
        HiboardRouter.removeViewImmediate(original, edge);
        check(edge.parent == wm9, "worker lifecycle queued on main");
        Handler.drain();
        check(
                edge.parent == null && wm9.immediates > 0,
                "immediate remove calls actual secondary immediate method");
        dm.changed(9);
        check(edge.parent == null, "removed routed view never resurrects");
        HiboardRouter.removeView(original, dim);
    }

    static void checkRestoreOrder(Context c, WindowManager original, WindowManager secondary) {
        // Both edge and body use the same OEM title. Replay actual add order, not title order.
        var dm = Context.DISPLAYS;
        View edge = new View(c), body = new View(c), dim = new View(c);

        for (var order :
                java.util.List.of(
                        java.util.List.of(edge, dim, body), java.util.List.of(body, dim, edge))) {
            dm.add(new Display(10, "Emulator2D"));

            for (View view : order) {
                String title = view == dim ? "SecondDimView" : "SecondVehicleHiboardBar";
                HiboardRouter.addView(original, view, params(title, 2));
            }

            HiboardRouter.updateViewLayout(
                    original, order.getFirst(), params("SecondVehicleHiboardBar", 2));
            secondary.addOrder.clear();
            dm.remove(10);
            check(secondary.addOrder.equals(order), "delayed 2106 attach must keep original order");
            dm.add(new Display(10, "Emulator2D"));
            secondary.addOrder.clear();
            dm.remove(10);
            check(secondary.addOrder.equals(order), "reattach must keep original order");

            for (View view : order) {
                HiboardRouter.removeViewImmediate(original, view);
            }
        }
    }

    static void checkMixedRestore(
            Context c, WindowManager primary, WindowManager secondary, int memory, boolean update) {
        var dm = Context.DISPLAYS;
        var target = memory == 1 ? primary : secondary;
        var other = memory == 1 ? secondary : primary;
        var display = dm.getDisplay(target.id);
        String bar = memory == 1 ? "VehicleHiBoardBarNewOTA" : "SecondVehicleHiboardBar";
        View edge = new View(c), dim = new View(c), body = new View(c), cancelled = new View(c);
        View peer = new View(c), rail = new View(c), foreign = new View(new Context("foreign", 0));
        var nav = params(bar, memory);

        nav.type = 2110;
        HiboardRouter.addView(
                primary, peer, params(memory == 1 ? "SecondDimView" : "DimView", 3 - memory));
        HiboardRouter.addView(
                primary, edge, params(memory == 1 ? "VehicleHiboardDelegate" : bar, memory));
        HiboardRouter.addView(
                primary, dim, params(memory == 1 ? "DimView" : "SecondDimView", memory));

        if (update) {
            HiboardRouter.addView(primary, body, params(bar, memory));
        }

        dm.remove(target.id);
        HiboardRouter.addView(primary, cancelled, params(bar, memory));
        dm.all.put(target.id, display); // Visible to resolve() before onDisplayAdded.
        HiboardRouter.removeView(primary, cancelled);
        HiboardRouter.addView(target, rail, nav);
        HiboardRouter.addView(target, foreign, params(bar, memory));
        target.addOrder.clear();
        int removes = target.removes, updates = target.updates;
        int peerOps = other.adds + other.updates + other.removes;
        var layout = params(bar, memory);

        if (update) {
            HiboardRouter.updateViewLayout(primary, body, layout);
        } else {
            HiboardRouter.addView(primary, body, layout);
        }

        check(target.attached.get(body) == layout, "body operation must not wait for callback");
        dm.add(display);
        dm.changed(target.id);
        check(
                target.addOrder.equals(java.util.List.of(edge, dim, body)),
                "mixed restore order: memory=" + memory + " update=" + update);
        check(
                target.removes == removes
                        && target.updates == updates
                        && cancelled.parent == null
                        && rail.parent == target
                        && foreign.parent == target
                        && peer.parent == other
                        && peerOps == other.adds + other.updates + other.removes,
                "callbacks must leave attached windows alone");
        var moved = params(bar, memory);
        HiboardRouter.updateViewLayout(primary, body, moved);
        check(target.attached.get(body) == moved && target.updates == updates + 1, "one update");
        HiboardRouter.removeViewImmediate(primary, body);
        dm.changed(target.id);
        check(body.parent == null && target.removes == removes + 1, "one removal, no revival");
        HiboardRouter.removeView(primary, edge);
        HiboardRouter.removeView(primary, dim);
        HiboardRouter.removeView(primary, peer);
        HiboardRouter.removeView(target, rail);
        HiboardRouter.removeView(target, foreign);
    }

    enum Recovery {
        EDGE_FAILURE,
        DIM_FAILURE,
        GEOMETRY,
        CORRECT_MEMORY,
        REMOVE_PENDING
    }

    static WindowManager.LayoutParams roleParams(int memory, String primary, String secondary) {
        return params(memory == 1 ? primary : secondary, memory);
    }

    static void checkPrefix(
            Context c,
            WindowManager primary,
            WindowManager secondary,
            int memory,
            Recovery recovery) {
        var dm = Context.DISPLAYS;
        var target = memory == 1 ? primary : secondary;
        var other = memory == 1 ? secondary : primary;
        var display = dm.getDisplay(target.id);
        View edge = new View(c), dim = new View(c), body = new View(c);
        View peer = new View(c), rail = new View(c);
        var edgeLayout = roleParams(memory, "VehicleHiboardDelegate", "SecondVehicleHiboardBar");
        var dimLayout = roleParams(memory, "DimView", "SecondDimView");
        var bodyLayout = roleParams(memory, "VehicleHiBoardBarNewOTA", "SecondVehicleHiboardBar");
        var nav = params("SecondScreenNavigationBar", 2);

        nav.type = 2110;
        HiboardRouter.addView(target, rail, nav);
        HiboardRouter.addView(primary, edge, edgeLayout);
        HiboardRouter.addView(primary, peer, roleParams(3 - memory, "DimView", "SecondDimView"));
        HiboardRouter.addView(primary, dim, dimLayout);
        HiboardRouter.addView(primary, body, bodyLayout);
        int peerOps = other.adds + other.removes + other.updates;
        int expectedRemoves = target.removes + (recovery == Recovery.CORRECT_MEMORY ? 2 : 3);
        int updates = target.updates;
        target.addOrder.clear();
        var order = java.util.List.of(edge, dim, body);
        var expected =
                switch (recovery) {
                    case EDGE_FAILURE, DIM_FAILURE -> {
                        dm.remove(target.id);
                        target.rejectOnce = recovery == Recovery.EDGE_FAILURE ? edge : dim;
                        dm.add(display);
                        check(
                                target.rejectOnce == null
                                        && target.addOrder.equals(
                                                recovery == Recovery.EDGE_FAILURE
                                                        ? java.util.List.of()
                                                        : java.util.List.of(edge)),
                                "stop at the first failed add: " + recovery);
                        yield order;
                    }
                    case GEOMETRY, REMOVE_PENDING -> {
                        display.width = 1280;
                        HiboardRouter.updateViewLayout(primary, edge, edgeLayout);
                        check(
                                edge.parent == null && dim.parent == null && body.parent == null,
                                "invalid geometry before callback must detach the whole role");

                        if (recovery == Recovery.REMOVE_PENDING) {
                            HiboardRouter.removeView(primary, dim);
                        }

                        display.width = 1920;
                        yield recovery == Recovery.REMOVE_PENDING
                                ? java.util.List.of(edge, body)
                                : order;
                    }
                    case CORRECT_MEMORY -> {
                        dimLayout.memoryType = 3 - memory;
                        HiboardRouter.updateViewLayout(primary, dim, dimLayout);
                        check(
                                dim.parent == null
                                        && edge.parent == target
                                        && body.parent == target,
                                "invalid tuple");
                        dimLayout.memoryType = memory;
                        HiboardRouter.updateViewLayout(primary, dim, dimLayout);
                        yield java.util.List.of(dim, body);
                    }
                };

        dm.changed(target.id);
        check(
                target.addOrder.equals(expected)
                        && target.attached.get(edge) == edgeLayout
                        && target.attached.get(body) == bodyLayout
                        && (recovery == Recovery.REMOVE_PENDING
                                ? dim.parent == null
                                : target.attached.get(dim) == dimLayout),
                "ordered first retry: " + recovery);
        dm.changed(target.id);
        check(
                target.addOrder.equals(expected)
                        && target.removes == expectedRemoves
                        && target.updates == updates
                        && target.attached.get(rail) == nav
                        && peer.parent == other
                        && peerOps == other.adds + other.removes + other.updates,
                "stable prefix, peer and rail: " + recovery);
        HiboardRouter.removeView(primary, edge);

        if (recovery != Recovery.REMOVE_PENDING) {
            HiboardRouter.removeView(primary, dim);
        }

        HiboardRouter.removeView(primary, body);
        HiboardRouter.removeView(primary, peer);
        HiboardRouter.removeView(target, rail);
    }

    static void checkPanelIsolation(Context c, WindowManager primary, WindowManager secondary) {
        // Launcher owns 2110. Its manager must not be selected by the Hiboard 2106 adapter.
        var launcher = new Context("com.qinggan.app.launcher", 0);
        View rail = new View(launcher);
        var nav = params("SecondScreenNavigationBar", 2);

        nav.type = 2110;
        nav.width = 145;
        HiboardRouter.addView(primary, rail, nav);
        View[] edges = {new View(c), new View(c), new View(c), new View(c)};
        String[] delegates = {
            "HiboardDelegate",
            "VehicleHiboardDelegate",
            "SecondHiboardDelegate",
            "SecondVehicleHiboardBar"
        };
        String[] bodies = {
            "HiboardBar", "VehicleHiBoardBarNewOTA", "SecondHiboardBar", "SecondVehicleHiboardBar"
        };

        for (int i = 0; i < edges.length; i++) {
            HiboardRouter.addView(primary, edges[i], params(delegates[i], 1 + i / 2));
        }

        for (int i = 0; i < edges.length; i++) {
            var target = i < 2 ? primary : secondary;
            View panel = new View(c);
            var layout = params(bodies[i], 1 + i / 2);
            HiboardRouter.addView(primary, panel, layout);
            nav.x = -145;
            HiboardRouter.updateViewLayout(primary, rail, nav);
            check(panel.parent == target && target.attached.get(panel) == layout, bodies[i]);
            HiboardRouter.removeView(primary, panel);
            nav.x = 0;
            HiboardRouter.updateViewLayout(primary, rail, nav);
            check(
                    panel.parent == null && primary.attached.get(rail) == nav,
                    "separate rail lifecycle");

            for (int j = 0; j < edges.length; j++) {
                check(edges[j].parent == (j < 2 ? primary : secondary), delegates[j]);
            }
        }

        for (View edge : edges) {
            HiboardRouter.removeView(primary, edge);
        }

        HiboardRouter.removeView(primary, rail);
    }

    static void checkPassthrough(Context c, WindowManager original) {
        for (String owner : new String[] {"foreign.owner", "com.qinggan.app.hiboard"}) {
            for (String title :
                    new String[] {
                        "SecondVehicleHiboardBar suffix", "SecondVehicleHiboardBar", null
                    }) {
                for (int type : new int[] {2106, 2038}) {
                    for (int memoryType : new int[] {0, 1, 2, 3}) {
                        if (owner.equals(c.owner)
                                && type == 2106
                                && "SecondVehicleHiboardBar".equals(title)
                                && memoryType == 2) {
                            continue;
                        }

                        View v = new View(new Context(owner, 0));
                        var p = params(title, memoryType);
                        p.type = type;
                        HiboardRouter.addView(original, v, p);
                        check(
                                v.parent == original && original.attached.get(v) == p,
                                "unrelated owner/type/title/memory keeps original manager and same"
                                        + " params");
                        HiboardRouter.updateViewLayout(original, v, p);
                        HiboardRouter.removeViewImmediate(original, v);
                    }
                }
            }
        }

        View generic = new View(c);
        var genericParams = new ViewGroup.LayoutParams();
        HiboardRouter.addView(original, generic, genericParams);
        HiboardRouter.updateViewLayout(original, generic, genericParams);
        check(
                original.attached.get(generic) == genericParams,
                "non-window LayoutParams passthrough");
        HiboardRouter.removeView(original, generic);

        for (String title : PRIMARY) {
            View v = new View(c);
            var p = params(title, 1);
            HiboardRouter.addView(original, v, p);
            check(v.parent == original && original.attached.get(v) == p, "primary exact tuple");
            HiboardRouter.removeView(original, v);
        }
    }
}

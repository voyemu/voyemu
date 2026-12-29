package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;

/** LIST walks each display bottom first, independently of the other displays. */
public final class DisplayListFenceTest {
    private static final Map<Integer, int[]> SIZES = new HashMap<>();

    // Reduced API 30 inventory: two full-screen windows on one display, one on another.
    private static String metadata(int order, String id, int display) {
        return "  Window #"
                + order
                + " Window{"
                + id
                + " u0 app}:\n"
                + "    mDisplayId="
                + display
                + " rootTaskId=1\n"
                + "    mOwnerUid=1000 showForAllUsers=false package=test.app appop=NONE\n"
                + "    mViewVisibility=0x0 mHaveFrame=true mObscured=false\n"
                + "    mHasSurface=true isReadyForDisplay()=true mWindowRemovalAllowed=false\n"
                + "    mFrame=[0,0][1920,720] last=[0,0][1920,720]\n"
                + "      mDrawState=HAS_DRAWN       mLastHidden=false\n"
                + "    isVisible=true\n";
    }

    private static Map<String, Window> inventory(String... ids) {
        Map<String, Window> windows = new LinkedHashMap<>();

        for (String id : ids) {
            windows.put(id, new Window(id, "app"));
        }

        WindowMetadata.assignDisplays(
                windows, metadata(9, "a", 0) + metadata(10, "b", 0) + metadata(12, "c", 1));

        return windows;
    }

    private static void check(Map<String, Window> after, boolean valid, String message) {
        check(inventory("b", "a", "c"), after, valid, message);
    }

    private static void check(
            Map<String, Window> before, Map<String, Window> after, boolean valid, String message) {
        String snapshot = WindowMetadata.identities(before, SIZES.keySet());

        for (ObserverSource source :
                Arrays.asList(
                        ObserverSource.STOCK, ObserverSource.FRAMEWORK, ObserverSource.BRIDGE)) {
            boolean stable = source.unchanged(snapshot, before, after, SIZES.keySet(), SIZES);

            if (stable != (valid && source != ObserverSource.BRIDGE)) {
                throw new AssertionError(source + ": " + message);
            }
        }
    }

    private static Map<String, Window> swapped() {
        return inventory("c", "b", "a");
    }

    private static Map<String, Window> overlay(boolean reordered, boolean touchable) {
        Map<String, Window> windows = reordered ? swapped() : inventory("b", "a", "c");
        String flags = touchable ? "NOT_FOCUSABLE" : "NOT_FOCUSABLE NOT_TOUCHABLE";
        String top = metadata(9, "a", 0) + "    fl=" + flags + "}\n";

        WindowMetadata.assignDisplays(windows, top + metadata(10, "b", 0) + metadata(12, "c", 1));
        boolean blocked = WindowStack.cover(windows.get("b"), windows.values(), 1920, 720) != null;

        if (blocked != touchable) {
            throw new AssertionError("unexpected touch cover");
        }

        return windows;
    }

    private static void touchFence() {
        for (boolean touchable : new boolean[] {true, false}) {
            Map<String, Window> before = overlay(false, touchable);

            for (boolean reordered : new boolean[] {false, true}) {
                check(before, overlay(reordered, !touchable), false, "stale touch cover");
            }

            check(before, overlay(true, touchable), true, "stable touch cover");
        }
    }

    private static void repeatedHeading() {
        String first = metadata(9, "a", 0);
        String rest = metadata(10, "b", 0) + metadata(12, "c", 1);
        String incomplete = first.replace("mFrame=", "missing=").replace("mDrawState=", "missing=");
        Map<String, Window> clean = inventory("b", "a", "c");
        Map<String, Window> repeated = swapped();

        for (String duplicate : Arrays.asList(metadata(8, "a", 0), metadata(9, "A", 0))) {
            for (String last : Arrays.asList(first, incomplete)) {
                WindowMetadata.assignDisplays(repeated, duplicate + last + rest);
                check(clean, repeated, false, "repeated WMS heading after LIST");
                check(repeated, clean, false, "repeated WMS heading before LIST");
            }
        }

        WindowMetadata.assignDisplays(repeated, first + rest);
        check(clean, repeated, true, "ambiguous heading leaked into the next WMS sample");
    }

    private static void hiddenDuplicate() {
        String overlay = metadata(8, "a", 0);
        String hidden = metadata(9, "a", 0).replace("mHasSurface=true", "mHasSurface=false");
        String rest = metadata(10, "b", 0) + metadata(12, "c", 1);
        Map<String, Window> clean = inventory("b", "a", "c");
        Map<String, Window> repeated = inventory("b", "a", "c");

        WindowMetadata.assignDisplays(clean, hidden + rest);
        WindowMetadata.assignDisplays(repeated, overlay + hidden + rest);

        for (ObserverSource source :
                Arrays.asList(ObserverSource.STOCK, ObserverSource.FRAMEWORK)) {
            Map<Integer, int[]> primary = java.util.Collections.singletonMap(0, SIZES.get(0));

            for (boolean duplicateBefore : new boolean[] {false, true}) {
                Map<String, Window> before = duplicateBefore ? repeated : clean;
                String snapshot = WindowMetadata.identities(before, primary.keySet());

                for (boolean duplicateAfter : new boolean[] {false, true}) {
                    Map<String, Window> after = duplicateAfter ? repeated : clean;
                    boolean stable =
                            source.unchanged(snapshot, before, after, primary.keySet(), primary);

                    if (stable == (duplicateBefore || duplicateAfter)) {
                        throw new AssertionError(source + ": last heading hid an overlay");
                    }
                }
            }

            Map<Integer, int[]> secondary = java.util.Collections.singletonMap(1, SIZES.get(1));

            if (!source.unchanged(
                    WindowMetadata.identities(clean, secondary.keySet()),
                    clean,
                    repeated,
                    secondary.keySet(),
                    secondary)) {
                throw new AssertionError(source + ": duplicate on unrelated display");
            }
        }

        Map<String, Window> reordered = swapped();
        WindowMetadata.assignDisplays(reordered, hidden + rest);
        check(clean, reordered, true, "single hidden window");
        check(repeated, reordered, false, "hidden duplicate before interleaved LIST");
        check(reordered, repeated, false, "hidden duplicate after interleaved LIST");
        WindowMetadata.assignDisplays(reordered, overlay + hidden + rest);
        check(repeated, reordered, false, "hidden duplicates on both sides of interleaved LIST");
    }

    private static void unchangedList() {
        Map<String, Window> clean = inventory("b", "a", "c");
        Map<String, Window> sample = inventory("b", "a", "c");
        String first = metadata(9, "a", 0);
        String rest = metadata(10, "b", 0) + metadata(12, "c", 1);

        for (ObserverSource source :
                Arrays.asList(ObserverSource.STOCK, ObserverSource.FRAMEWORK)) {
            WindowMetadata.assignDisplays(sample, first + rest);
            expect(source, clean, sample, true, "stable LIST");
            WindowMetadata.assignDisplays(sample, metadata(8, "a", 0) + first + rest);
            expect(source, clean, sample, false, "repeated heading after stable LIST");
            expect(source, sample, clean, false, "repeated heading before stable LIST");
            WindowMetadata.assignDisplays(
                    sample, metadata(9, "b", 0) + metadata(10, "a", 0) + metadata(12, "c", 1));
            expect(source, clean, sample, false, "overlap reversed under stable LIST");
            sample.get("b").order = 10;
            expect(source, clean, sample, false, "ambiguous WMS position");
            sample.get("b").order = null;
            expect(source, clean, sample, false, "missing WMS position");
            WindowMetadata.assignDisplays(
                    sample, metadata(1, "c", 1) + metadata(2, "a", 0) + metadata(3, "b", 0));
            expect(source, clean, sample, true, "independent display and renumbering");
            Map<String, Window> separate = inventory("b", "a", "c");
            sample.get("a").order = 4;
            separate.get("a").frame[2] = sample.get("a").frame[2] = 960;
            separate.get("b").frame[0] = sample.get("b").frame[0] = 960;
            expect(source, separate, sample, true, "disjoint windows reordered");
        }
    }

    private static void expect(
            ObserverSource source,
            Map<String, Window> before,
            Map<String, Window> after,
            boolean valid,
            String message) {
        String snapshot = WindowMetadata.identities(before, SIZES.keySet());

        if (source.unchanged(snapshot, before, after, SIZES.keySet(), SIZES) != valid) {
            throw new AssertionError(source + ": " + message);
        }
    }

    private static void ambiguous() {
        Map<String, Window> before = inventory("b", "a", "c"), after = swapped();
        String snapshot = WindowMetadata.identities(before, SIZES.keySet());

        before.get("b").ownerUid = after.get("b").ownerUid = 1001;

        if (ObserverSource.STOCK.unchanged(snapshot, before, after, SIZES.keySet(), SIZES)) {
            throw new AssertionError("original identity was not checked");
        }

        before.get("b").display = after.get("b").display = null;
        snapshot = WindowMetadata.identities(before, SIZES.keySet());

        if (ObserverSource.STOCK.unchanged(snapshot, before, after, SIZES.keySet(), SIZES)) {
            throw new AssertionError("unknown display was reordered");
        }
    }

    public static void main(String[] args) {
        SIZES.put(0, new int[] {1920, 720});
        SIZES.put(1, new int[] {1920, 720});
        check(swapped(), true, "independent displays rejected");
        ambiguous();
        repeatedHeading();
        hiddenDuplicate();
        unchangedList();
        touchFence();
        check(inventory("c", "a", "b"), false, "same-display LIST changed");
        check(inventory("c", "b"), false, "missing window");
        check(inventory("c", "b", "a", "d"), false, "unassigned window entered");
        Map<String, Window> changed = swapped();
        changed.get("b").order = 8;
        check(changed, false, "WMS stack changed");
        changed.get("b").order = null;
        check(changed, false, "unverified WMS order");
        changed = swapped();
        changed.get("c").display = 0;
        check(changed, false, "window moved");
        changed = swapped();
        changed.get("c").frame[2]--;
        check(changed, false, "geometry changed");
        changed = swapped();
        changed.get("b").ownerUid = 1001;
        check(changed, false, "owner changed");
        changed = swapped();
        changed.get("a").obscured = true;
        check(changed, false, "participation changed");
        changed = swapped();
        changed.get("a").hasSurface = false;
        check(changed, false, "surface lost");
        System.out.println("ok");
    }
}

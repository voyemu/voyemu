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

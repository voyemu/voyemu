package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.Arrays;
import java.util.Collections;
import java.util.Map;

public final class SurfaceVisibilityTest {
    // Reduced API 30 animator dump: the wallpaper has drawn but its surface alpha is zero.
    private static final String SURFACE =
            "      Surface: shown=true layer=0 alpha=0.0 rect=(-95.099976,-122.700005)"
                    + " 1920 x 720 transform=(1.0896876, 0.0, 1.0893055, 0.0)\n";
    private static final Map<Integer, int[]> SIZES =
            Collections.singletonMap(2, new int[] {1902, 540});

    private static Window parse(String surface) {
        Window window = new Window("ab", "wallpaper");

        WindowMetadata.assignDisplays(
                Collections.singletonMap("ab", window),
                "  Window #20 Window{ab u0 wallpaper}:\n"
                    + "    mDisplayId=2 rootTaskId=15\n"
                    + "    mViewVisibility=0x0 mHaveFrame=true mObscured=false\n"
                    + "    mHasSurface=true isReadyForDisplay()=true mWindowRemovalAllowed=false\n"
                    + "    mFrame=[0,0][1902,713] last=[0,0][1902,713]\n"
                    + "    WindowStateAnimator{c0 wallpaper}:\n"
                        + surface
                        + "      mDrawState=HAS_DRAWN       mLastHidden=false\n"
                        + "    isOnScreen=true\n"
                        + "    isVisible=true\n");

        return window;
    }

    private static void check(
            ObserverSource source, Window window, boolean expected, String message) {
        if (source.window(window, 1902, 540) != expected) {
            throw new AssertionError(source + ": " + message);
        }
    }

    private static void changed(ObserverSource source, Window first, Window second) {
        Map<String, Window> before = Collections.singletonMap("ab", first);
        Map<String, Window> after = Collections.singletonMap("ab", second);
        String snapshot = WindowMetadata.identities(before, SIZES.keySet());

        if (source.unchanged(snapshot, before, after, SIZES.keySet(), SIZES)) {
            throw new AssertionError("surface transition escaped the fence");
        }
    }

    public static void main(String[] args) {
        Window zero = parse(SURFACE);
        Window partial = parse(SURFACE.replace("alpha=0.0", "alpha=0.01"));
        Window hidden =
                parse(
                        SURFACE.replace("shown=true", "shown=false")
                                .replace("alpha=0.0", "alpha=1.0"));

        check(ObserverSource.BRIDGE, zero, true, "legacy policy changed");

        for (ObserverSource source :
                Arrays.asList(ObserverSource.STOCK, ObserverSource.FRAMEWORK)) {
            check(source, zero, false, "zero alpha surface leaked");
            check(source, hidden, false, "hidden surface leaked");
            check(source, partial, true, "positive alpha lost");
            check(source, parse(SURFACE.replace("alpha=0.0", "alpha=1.0E-4")), true, "small alpha");
            check(source, parse(""), true, "missing animator is not evidence of hiding");
            check(
                    source,
                    parse("      mSurface=Surface: shown=false layer=0 alpha=0.0\n"),
                    true,
                    "unrelated field");
            changed(source, zero, partial);
            changed(source, partial, hidden);
            Window blocker = parse(SURFACE);
            blocker.touchable = true;
            blocker.order = 1;

            if (source.participation(blocker, 1902, 540) != ObserverSource.Participation.INPUT_ONLY
                    || WindowStack.cover(partial, Collections.singleton(blocker), 1902, 540)
                            != blocker) {
                throw new AssertionError("transparent input blocker lost");
            }

            changed(source, blocker, zero);
            blocker.touchable = false;

            if (source.participation(blocker, 1902, 540) != ObserverSource.Participation.HIDDEN) {
                throw new AssertionError("untouchable surface blocked input");
            }

            blocker.drawn = false;
            changed(source, blocker, zero);

            Window cropped = parse(SURFACE.replace("alpha=0.0", "alpha=1.0"));
            cropped.frame[0] = 1901;
            check(source, cropped, true, "last column lost");
            cropped.obscured = true;
            check(source, cropped, false, "obscured window leaked");
            cropped.obscured = false;
            cropped.drawn = false;
            check(source, cropped, false, "undrawn window leaked");
        }

        System.out.println("ok");
    }
}

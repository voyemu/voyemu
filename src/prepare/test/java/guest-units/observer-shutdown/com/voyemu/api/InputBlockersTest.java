package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import org.json.JSONObject;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Collections;
import java.util.Map;

/** The host ui_tree test feeds this same observer record through input dispatch. */
public final class InputBlockersTest {
    private static final String SURFACE = "      Surface: shown=true layer=0 alpha=0.0\n";

    private static Map<String, Window> inventory(String surface, String flags) {
        Window target = new Window("ab", "target");
        Window overlay = new Window("cd", "overlay");
        Map<String, Window> windows = new java.util.LinkedHashMap<>();

        windows.put(target.hash, target);
        windows.put(overlay.hash, overlay);
        String state =
                """
                    mDisplayId=0
                    mViewVisibility=0x0 mObscured=false
                    mHasSurface=true
                    mDrawState=HAS_DRAWN
                    isVisible=true
                """;
        WindowMetadata.assignDisplays(
                windows,
                "  Window #1 Window{cd u0 overlay}:\n"
                        + state
                        + "    fl="
                        + flags
                        + "}\n    mFrame=[25,30][35,50]\n"
                        + surface
                        + "  Window #2 Window{ab u0 target}:\n"
                        + state
                        + "    mFrame=[0,0][1920,720]\n");

        return windows;
    }

    private static void inputOnly(ObserverSource source, String wire) throws Exception {
        Map<Integer, int[]> sizes = Collections.singletonMap(0, new int[] {1920, 720});
        Map<String, Window> before = inventory(SURFACE, "NOT_FOCUSABLE");
        Map<String, Window> after = inventory(SURFACE, "NOT_FOCUSABLE");
        String snapshot = WindowMetadata.identities(before, sizes.keySet());

        if (!source.unchanged(snapshot, before, after, sizes.keySet(), sizes)) {
            throw new AssertionError("stable transparent overlay rejected");
        }

        Window overlay = before.get("cd");

        if (source.window(overlay, 1920, 720)
                || !AttachedJson.surface(30, source.inputBlockers(before.values(), 0, 1920, 720))
                        .toString()
                        .equals(wire)) {
            throw new AssertionError("partial blocker not separated from visible windows");
        }

        after.get("cd").order = 3;

        if (source.unchanged(snapshot, before, after, sizes.keySet(), sizes)) {
            throw new AssertionError("input overlay crossed the target");
        }

        inactive(source, before);
    }

    private static void inactive(ObserverSource source, Map<String, Window> before) {
        Window overlay = before.get("cd");

        if (!source.inputBlockers(inventory(SURFACE, "NOT_TOUCHABLE").values(), 0, 1920, 720)
                        .isEmpty()
                || !source.inputBlockers(before.values(), 1, 1920, 720).isEmpty()
                || !source.inputBlockers(
                                inventory(
                                                SURFACE.replace("shown=true", "shown=false"),
                                                "NOT_FOCUSABLE")
                                        .values(),
                                0,
                                1920,
                                720)
                        .isEmpty()) {
            throw new AssertionError("inactive overlay blocked input");
        }

        overlay.visible = false;

        if (!source.inputBlockers(before.values(), 0, 1920, 720).isEmpty()) {
            throw new AssertionError("hidden window blocked input");
        }

        overlay.visible = true;
        overlay.display = null;

        if (source.inputBlockers(before.values(), 0, 1920, 720) != null) {
            throw new AssertionError("unknown display admitted");
        }

        overlay.display = 0;
        overlay.transformed = true;

        if (source.inputBlockers(before.values(), 0, 1920, 720) != null) {
            throw new AssertionError("transformed blocker admitted");
        }

        overlay.transformed = false;
        overlay.frame = null;

        if (source.inputBlockers(before.values(), 0, 1920, 720) != null) {
            throw new AssertionError("unknown geometry admitted");
        }
    }

    public static void main(String[] args) throws Exception {
        Path file = Path.of(args[0], "src/app/api/input_blockers.fixture.json");
        String wire = new JSONObject(Files.readString(file)).toString();

        inputOnly(ObserverSource.FRAMEWORK, wire);
        inputOnly(ObserverSource.STOCK, wire);
    }
}

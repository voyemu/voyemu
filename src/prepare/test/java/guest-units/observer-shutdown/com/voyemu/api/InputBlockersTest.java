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

    private static final String STATE =
            """
                mDisplayId=0
                mViewVisibility=0x0 mObscured=false
                mHasSurface=true
                mDrawState=HAS_DRAWN
                isVisible=true
            """;

    private static Map<String, Window> inventory(String surface, String flags) {
        Map<String, Window> windows = ViewServer.parseList("ab target\ncd overlay\nDONE.\n");

        WindowMetadata.assignDisplays(
                windows,
                "  Window #1 Window{cd u0 overlay}:\n"
                        + STATE
                        + "    fl="
                        + flags
                        + "}\n    mFrame=[25,30][35,50]\n"
                        + surface
                        + "  Window #2 Window{ab u0 target}:\n"
                        + STATE
                        + "    mFrame=[0,0][1920,720]\n");

        return windows;
    }

    private static Map<String, Window> disjoint(boolean visible, boolean reversed) {
        Map<String, Window> windows =
                ViewServer.parseList("cd overlay\r\n4ebc658 Navigation\r\nDONE.\r\n");
        String target = " Window{4ebc658 u0 Navigation}:\n" + STATE + "    mFrame=[0,0][20,720]\n";
        String overlay =
                " Window{cd u0 overlay}:\n"
                        + STATE
                        + "    fl=NOT_FOCUSABLE}\n    mFrame=[25,30][35,50]\n"
                        + (visible ? SURFACE.replace("alpha=0.0", "alpha=1.0") : SURFACE);

        WindowMetadata.assignDisplays(
                windows,
                "  Window #1"
                        + (reversed ? overlay : target)
                        + "  Window #2"
                        + (reversed ? target : overlay));

        return windows;
    }

    private static JSONObject reordered(ObserverSource source, boolean visible) throws Exception {
        Map<Integer, int[]> sizes = Collections.singletonMap(0, new int[] {1920, 720});
        Map<String, Window> before = disjoint(visible, false);
        Map<String, Window> after = disjoint(visible, true);
        String snapshot = WindowMetadata.identities(before, sizes.keySet());
        JSONObject surface =
                AttachedJson.surface(30).put("display_id", 0).put("width", 1920).put("height", 720);

        if (source.window(before.get("cd"), 1920, 720) != visible
                || !source.unchanged(snapshot, before, after, sizes.keySet(), sizes)) {
            throw new AssertionError("disjoint windows invalidated the tree");
        }

        AttachedJson.finishInput(
                surface,
                source,
                before,
                after,
                visible ? java.util.Set.of("4ebc658", "cd") : java.util.Set.of("4ebc658"));

        return surface;
    }

    private static JSONObject inputOnly(ObserverSource source) throws Exception {
        Map<Integer, int[]> sizes = Collections.singletonMap(0, new int[] {1920, 720});
        Map<String, Window> before = inventory(SURFACE, "NOT_FOCUSABLE");
        Map<String, Window> after = inventory(SURFACE, "NOT_FOCUSABLE");
        String snapshot = WindowMetadata.identities(before, sizes.keySet());

        if (!source.unchanged(snapshot, before, after, sizes.keySet(), sizes)) {
            throw new AssertionError("stable transparent overlay rejected");
        }

        Window overlay = before.get("cd");

        JSONObject surface =
                AttachedJson.surface(30).put("display_id", 0).put("width", 1920).put("height", 720);
        AttachedJson.finishInput(surface, source, before, after, java.util.Set.of("ab"));

        if (source.window(overlay, 1920, 720)) {
            throw new AssertionError("partial blocker not separated from visible windows");
        }

        after.get("cd").order = 3;

        if (source.unchanged(snapshot, before, after, sizes.keySet(), sizes)) {
            throw new AssertionError("input overlay crossed the target");
        }

        inactive(source, before);

        return surface;
    }

    private static java.util.List<java.util.List<Integer>> blockers(
            ObserverSource source, Map<String, Window> windows, int display) {
        return source.inputBlockers(
                windows.values(), windows, java.util.Set.of("ab"), display, 1920, 720);
    }

    private static void inactive(ObserverSource source, Map<String, Window> before) {
        Window overlay = before.get("cd");

        if (!blockers(source, inventory(SURFACE, "NOT_TOUCHABLE"), 0).isEmpty()
                || !blockers(source, before, 1).isEmpty()
                || !blockers(
                                source,
                                inventory(
                                        SURFACE.replace("shown=true", "shown=false"),
                                        "NOT_FOCUSABLE"),
                                0)
                        .isEmpty()) {
            throw new AssertionError("inactive overlay blocked input");
        }

        overlay.visible = false;

        if (!blockers(source, before, 0).isEmpty()) {
            throw new AssertionError("hidden window blocked input");
        }

        overlay.visible = true;
        overlay.display = null;

        if (blockers(source, before, 0) != null) {
            throw new AssertionError("unknown display admitted");
        }

        overlay.display = 0;
        overlay.transformed = true;

        if (blockers(source, before, 0) != null) {
            throw new AssertionError("transformed blocker admitted");
        }

        overlay.transformed = false;
        overlay.frame = null;

        if (blockers(source, before, 0) != null) {
            throw new AssertionError("unknown geometry admitted");
        }
    }

    public static void main(String[] args) throws Exception {
        Path file = Path.of(args[0], "src/app/api/input_blockers.fixture.json");
        String wire = new JSONObject(Files.readString(file)).toString();

        for (ObserverSource source :
                java.util.List.of(ObserverSource.FRAMEWORK, ObserverSource.STOCK)) {
            JSONObject actual =
                    new JSONObject()
                            .put("stable", inputOnly(source))
                            .put("transparent", reordered(source, false))
                            .put("visible", reordered(source, true));

            if (!wire.equals(actual.toString())) {
                throw new AssertionError(
                        source + ": input order differs from host fixture: " + actual);
            }
        }
    }
}

package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public final class VisibilityTest {
    private static final int WIDTH = 1920, HEIGHT = 720;

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static Window shown(int[] frame) {
        Window window = new Window("a1", "app");

        window.display = 0;
        window.visible = true;
        window.hasSurface = true;
        window.drawn = true;
        window.viewVisible = true;
        window.frame = frame;

        return window;
    }

    private static void windows() {
        int[] full = {0, 0, WIDTH, HEIGHT};

        require(Visibility.window(shown(full), WIDTH, HEIGHT), "a shown window is visible");
        Window hidden = shown(full);
        hidden.visible = false;
        require(!Visibility.window(hidden, WIDTH, HEIGHT), "isVisible=false hides the window");
        Window undrawn = shown(full);
        undrawn.drawn = false;
        require(!Visibility.window(undrawn, WIDTH, HEIGHT), "an undrawn window is hidden");
        Window surfaceless = shown(full);
        surfaceless.hasSurface = false;
        require(!Visibility.window(surfaceless, WIDTH, HEIGHT), "no surface hides the window");
        Window gone = shown(full);
        gone.viewVisible = false;
        require(!Visibility.window(gone, WIDTH, HEIGHT), "a hidden root view hides the window");
        Window unknown = shown(full);
        unknown.drawn = null;
        require(!Visibility.window(unknown, WIDTH, HEIGHT), "an unknown state is not visible");
        require(
                !Visibility.window(shown(new int[] {0, 0, WIDTH, 0}), WIDTH, HEIGHT),
                "a zero-height status bar is hidden");
        require(!Visibility.window(shown(null), WIDTH, HEIGHT), "an unknown frame is not visible");
        require(
                !Visibility.window(shown(new int[] {WIDTH, 0, WIDTH + 100, HEIGHT}), WIDTH, HEIGHT),
                "a frame beside the display is hidden");
        require(
                Visibility.window(shown(new int[] {-10, -10, 20, 20}), WIDTH, HEIGHT),
                "a frame partly on the display is visible");
    }

    private static Map<String, String> view(int left, int top, int right, int bottom) {
        Map<String, String> properties = new LinkedHashMap<>();

        properties.put("voyemu:bridge_version", "1");
        properties.put("layout:mLeft", Integer.toString(left));
        properties.put("layout:mTop", Integer.toString(top));
        properties.put("layout:mRight", Integer.toString(right));
        properties.put("layout:mBottom", Integer.toString(bottom));
        properties.put("getVisibility()", "0");
        properties.put("drawing:getAlpha()", "1.0");
        properties.put("voyemu:shown", "true");

        return properties;
    }

    private static List<String> ids(Visibility.Tree tree) {
        List<String> ids = new ArrayList<>();

        for (ViewDump.Node node : tree.nodes) {
            ids.add(node.identity);
        }

        return ids;
    }

    private static void nodes() {
        Map<String, String> rootView = view(0, 0, 400, 200),
                gone = view(0, 0, 100, 100),
                underGone = view(0, 0, 50, 50),
                invisible = view(0, 0, 100, 100),
                transparent = view(0, 0, 100, 100),
                underTransparent = view(0, 0, 50, 50),
                empty = view(10, 10, 10, 50),
                outside = view(500, 0, 600, 100),
                partial = view(300, 100, 500, 300),
                text = view(0, 0, 80, 40),
                unshown = view(0, 0, 100, 100),
                legacy = new LinkedHashMap<>(view(0, 0, 100, 100));

        gone.put("getVisibility()", "8");
        invisible.put("getVisibility()", "4");
        transparent.put("drawing:getAlpha()", "0.0");
        unshown.put("voyemu:shown", "false");
        legacy.remove("voyemu:bridge_version");
        legacy.put("getVisibility()", "VISIBLE");
        List<ViewDump.Node> parsed =
                Arrays.asList(
                        new ViewDump.Node("Root@1", null, rootView),
                        new ViewDump.Node("Gone@2", "Root@1", gone),
                        new ViewDump.Node("UnderGone@3", "Gone@2", underGone),
                        new ViewDump.Node("Invisible@4", "Root@1", invisible),
                        new ViewDump.Node("Transparent@5", "Root@1", transparent),
                        new ViewDump.Node("UnderTransparent@6", "Transparent@5", underTransparent),
                        new ViewDump.Node("Empty@7", "Root@1", empty),
                        new ViewDump.Node("Outside@8", "Root@1", outside),
                        new ViewDump.Node("Partial@9", "Root@1", partial),
                        new ViewDump.Node("Text@a", "Partial@9", text),
                        new ViewDump.Node("Unshown@b", "Root@1", unshown),
                        new ViewDump.Node("Legacy@c", "Root@1", legacy));
        Map<String, int[]> screen = new LinkedHashMap<>();
        // The window lies at (100, 50); every screen rectangle is the local one moved there.
        screen.put("Root@1", new int[] {100, 50, 500, 250});
        screen.put("Outside@8", new int[] {600, 50, 700, 150});
        screen.put("Partial@9", new int[] {400, 150, 600, 350});
        screen.put("Text@a", new int[] {550, 300, 630, 340});
        screen.put("Legacy@c", new int[] {100, 50, 200, 150});
        int[] frame = {100, 50, 500, 250};
        Visibility.Tree tree = Visibility.nodes(parsed, screen, frame, WIDTH, HEIGHT);

        require(
                ids(tree)
                        .equals(
                                Arrays.asList(
                                        "Root@1", "Outside@8", "Partial@9", "Text@a", "Legacy@c")),
                "only drawn nodes remain, got " + ids(tree));
        require(
                Arrays.equals(tree.clips.get("Partial@9"), new int[] {400, 150, 500, 250})
                        && Visibility.onScreen(tree.clips.get("Partial@9")),
                "a node is clipped by its parent");
        require(
                Arrays.equals(tree.clips.get("Outside@8"), new int[] {600, 50, 600, 50})
                        && !Visibility.onScreen(tree.clips.get("Outside@8")),
                "a node beside its window frame is off screen");
        require(
                Arrays.equals(tree.clips.get("Text@a"), new int[] {550, 300, 550, 300})
                        && !Visibility.onScreen(tree.clips.get("Text@a")),
                "a node outside its parent clip is off screen");

        // A window partly beside the display clips its nodes to the display.
        Map<String, int[]> edgeScreen = new LinkedHashMap<>();
        edgeScreen.put("Root@1", new int[] {1800, 50, 2200, 250});
        Visibility.Tree edge =
                Visibility.nodes(
                        parsed.subList(0, 1),
                        edgeScreen,
                        new int[] {1800, 50, 2200, 250},
                        WIDTH,
                        HEIGHT);
        require(
                Arrays.equals(edge.clips.get("Root@1"), new int[] {1800, 50, 1920, 250}),
                "the display clips the window");

        // Without screen geometry, as under a window transform, the other rules still apply.
        Visibility.Tree unknown =
                Visibility.nodes(parsed, new LinkedHashMap<>(), frame, WIDTH, HEIGHT);
        require(
                ids(unknown)
                        .equals(
                                Arrays.asList(
                                        "Root@1", "Outside@8", "Partial@9", "Text@a", "Legacy@c")),
                "unknown geometry keeps visibility, alpha and size rules, got " + ids(unknown));
        require(unknown.clips.isEmpty(), "unknown geometry has no clip");

        Map<String, String> hiddenRoot = view(0, 0, 400, 200);
        hiddenRoot.put("drawing:getAlpha()", "0");
        require(
                Visibility.nodes(
                                Arrays.asList(
                                        new ViewDump.Node("Root@1", null, hiddenRoot),
                                        new ViewDump.Node("Child@2", "Root@1", view(0, 0, 9, 9))),
                                screen,
                                frame,
                                WIDTH,
                                HEIGHT)
                        .nodes
                        .isEmpty(),
                "a transparent root hides the whole tree");
        Map<String, String> noAlpha = view(0, 0, 400, 200);
        noAlpha.remove("drawing:getAlpha()");
        require(
                Visibility.nodes(
                                Arrays.asList(new ViewDump.Node("Root@1", null, noAlpha)),
                                new LinkedHashMap<>(),
                                frame,
                                WIDTH,
                                HEIGHT)
                        .nodes
                        .isEmpty(),
                "an unknown alpha is not visible");
    }

    // A settings list scrolled to its top: a row below the display edge stays off screen.
    private static void scrolledList() {
        List<ViewDump.Node> parsed =
                Arrays.asList(
                        new ViewDump.Node("Decor@1", null, view(0, 0, WIDTH, HEIGHT)),
                        new ViewDump.Node("Scroll@2", "Decor@1", view(0, 80, WIDTH, HEIGHT)),
                        new ViewDump.Node("Content@3", "Scroll@2", view(0, 0, WIDTH, 1500)),
                        new ViewDump.Node("Wifi@4", "Content@3", view(0, 20, WIDTH, 100)),
                        new ViewDump.Node("Sound@5", "Content@3", view(0, 600, WIDTH, 680)),
                        new ViewDump.Node("Voboost@6", "Content@3", view(0, 1090, WIDTH, 1170)),
                        new ViewDump.Node("Label@7", "Voboost@6", view(40, 20, 400, 60)));
        Map<String, int[]> screen = new LinkedHashMap<>();

        screen.put("Decor@1", new int[] {0, 0, WIDTH, HEIGHT});
        screen.put("Scroll@2", new int[] {0, 80, WIDTH, HEIGHT});
        screen.put("Content@3", new int[] {0, 80, WIDTH, 1580});
        screen.put("Wifi@4", new int[] {0, 100, WIDTH, 180});
        screen.put("Sound@5", new int[] {0, 680, WIDTH, 760});
        screen.put("Voboost@6", new int[] {0, 1170, WIDTH, 1250});
        screen.put("Label@7", new int[] {40, 1190, 400, 1230});
        Visibility.Tree tree =
                Visibility.nodes(parsed, screen, new int[] {0, 0, WIDTH, HEIGHT}, WIDTH, HEIGHT);

        require(ids(tree).size() == parsed.size(), "every laid out row stays, got " + ids(tree));
        require(
                Arrays.equals(tree.clips.get("Voboost@6"), new int[] {0, HEIGHT, 0, HEIGHT})
                        && !Visibility.onScreen(tree.clips.get("Voboost@6")),
                "a row below the display edge is off screen with an empty clip");
        require(
                !Visibility.onScreen(tree.clips.get("Label@7")),
                "the subtree of an off-screen row is off screen");
        require(
                Arrays.equals(tree.clips.get("Content@3"), new int[] {0, 80, WIDTH, HEIGHT}),
                "the scrolled content is clipped by its container");
        require(
                Arrays.equals(tree.clips.get("Wifi@4"), new int[] {0, 100, WIDTH, 180})
                        && Visibility.onScreen(tree.clips.get("Wifi@4")),
                "a row on the display keeps its bounds");
        require(
                Arrays.equals(tree.clips.get("Sound@5"), new int[] {0, 680, WIDTH, HEIGHT})
                        && Visibility.onScreen(tree.clips.get("Sound@5")),
                "a row across the bottom edge keeps only its visible part");
    }

    public static void main(String[] args) {
        windows();
        nodes();
        scrolledList();
        System.out.print("ok");
    }
}

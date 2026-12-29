package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * What an observation reports: only windows that the screen shows and views that they draw. A fact
 * that the guest does not state counts as not visible.
 */
final class Visibility {
    private Visibility() {}

    /**
     * The reported nodes of one window in dump order, the screen bounds of the window nodes where
     * known and the part of each reported node with known bounds that lies on the screen.
     */
    static final class Tree {
        final List<ViewDump.Node> nodes = new ArrayList<>();
        final Map<String, int[]> screen;
        // The part of the node inside the window frame, the display and every ancestor, collapsed
        // to a point when empty; absent when the screen geometry of the node is unknown.
        final Map<String, int[]> clips = new HashMap<>();

        Tree(Map<String, int[]> screen) {
            this.screen = screen;
        }
    }

    /**
     * Whether the WindowManager shows the window: it is visible, has a surface, has drawn, its root
     * view is VISIBLE and its frame has an area inside the display of the given size.
     */
    static boolean window(Window window, int width, int height) {
        return Boolean.TRUE.equals(window.visible)
                && Boolean.TRUE.equals(window.hasSurface)
                && Boolean.TRUE.equals(window.drawn)
                && Boolean.TRUE.equals(window.viewVisible)
                && window.frame != null
                && area(intersect(window.frame, new int[] {0, 0, width, height}));
    }

    // WMS marks windows below a fully obscuring window. A touch blocker alone may be translucent.
    static boolean stockWindow(Window window, int width, int height) {
        return !Boolean.TRUE.equals(window.obscured) && window(window, width, height);
    }

    /** Whether a clip has an area: the node shows a part of itself on the screen. */
    static boolean onScreen(int[] clip) {
        return area(clip);
    }

    /**
     * The reported nodes of a window with the given frame on a display of the given size. A node is
     * reported when it and every ancestor are VISIBLE, shown, opaque above zero and of a positive
     * size. When its screen bounds are known, its clip is its part inside the window frame, the
     * display and the clip of its parent; a node with an empty clip, such as a list row scrolled
     * past the display edge, stays in the tree off screen together with its descendants. A view
     * group clips its children as by default, because the dump does not state clipChildren. A node
     * with unknown screen bounds keeps every other rule, and so do its descendants.
     */
    static Tree nodes(
            List<ViewDump.Node> parsed,
            Map<String, int[]> screenBounds,
            int[] frame,
            int width,
            int height) {
        Tree tree = new Tree(screenBounds);
        int[] root = intersect(frame, new int[] {0, 0, width, height});
        Set<String> kept = new HashSet<>();

        for (ViewDump.Node node : parsed) {
            if ((node.parent != null && !kept.contains(node.parent)) || !own(node)) {
                continue;
            }

            int[] screen = screenBounds.get(node.identity);
            int[] parentClip = node.parent == null ? root : tree.clips.get(node.parent);

            if (screen != null && parentClip != null) {
                tree.clips.put(
                        node.identity,
                        Geometry.clip(
                                screen[0],
                                screen[1],
                                screen[2],
                                screen[3],
                                parentClip,
                                width,
                                height));
            }

            kept.add(node.identity);
            tree.nodes.add(node);
        }

        return tree;
    }

    // The own state of a node: VISIBLE, not stated as hidden, alpha above zero and a positive size.
    private static boolean own(ViewDump.Node node) {
        boolean bridge = BridgeMetadata.present(node);
        Double alpha = ViewProperties.number(node, "drawing:getAlpha()");
        Integer left = ViewProperties.integer(node, "layout:mLeft"),
                top = ViewProperties.integer(node, "layout:mTop"),
                right = ViewProperties.integer(node, "layout:mRight"),
                bottom = ViewProperties.integer(node, "layout:mBottom");

        return "VISIBLE"
                        .equals(
                                AttachedJson.visibility(
                                        ViewProperties.value(node, "getVisibility()"), bridge))
                && !(bridge && Boolean.FALSE.equals(ViewProperties.bool(node, "voyemu:shown")))
                && alpha != null
                && alpha > 0
                && left != null
                && top != null
                && right != null
                && bottom != null
                && right > left
                && bottom > top;
    }

    static boolean overlap(int[] a, int[] b) {
        return area(intersect(a, b));
    }

    private static int[] intersect(int[] a, int[] b) {
        return new int[] {
            Math.max(a[0], b[0]), Math.max(a[1], b[1]), Math.min(a[2], b[2]), Math.min(a[3], b[3])
        };
    }

    private static boolean area(int[] rect) {
        return rect[2] > rect[0] && rect[3] > rect[1];
    }
}

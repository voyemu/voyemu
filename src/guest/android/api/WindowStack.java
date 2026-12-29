package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.ArrayList;
import java.util.Collection;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** Window stacking from the WindowManager order, which lists the top window first. */
final class WindowStack {
    private static final Integer INPUT_METHOD = Integer.valueOf(2011);

    private WindowStack() {}

    /**
     * The layer of every window with a known display and order: the number of windows below it on
     * the same display, so a higher layer lies above a lower one.
     */
    static Map<String, Integer> layers(Collection<Window> windows) {
        Map<String, Integer> layers = new HashMap<>();

        for (Window window : windows) {
            if (window.display == null || window.order == null) {
                continue;
            }

            int below = 0;

            for (Window other : windows) {
                if (other != window
                        && window.display.equals(other.display)
                        && other.order != null
                        && other.order > window.order) {
                    ++below;
                }
            }

            layers.put(window.hash, below);
        }

        return layers;
    }

    /**
     * The nearest window above the given one that covers the whole display and takes touch: it is
     * visible and touchable, and its frame contains the display. The input method is never such a
     * window because its insets limit touch to the keyboard. Null when no such window is known.
     */
    static Window cover(Window window, Collection<Window> windows, int width, int height) {
        if (window.display == null || window.order == null) {
            return null;
        }

        Window nearest = null;

        for (Window other : windows) {
            if (other == window
                    || !window.display.equals(other.display)
                    || other.order == null
                    || other.order >= window.order
                    || !Boolean.TRUE.equals(other.visible)
                    || !Boolean.TRUE.equals(other.touchable)
                    || INPUT_METHOD.equals(other.type)
                    || other.frame == null
                    || other.frame[0] > 0
                    || other.frame[1] > 0
                    || other.frame[2] < width
                    || other.frame[3] < height) {
                continue;
            }

            if (nearest == null || other.order > nearest.order) {
                nearest = other;
            }
        }

        return nearest;
    }

    // Compare with the already checked part of the stack, including transparent input windows.
    static boolean stableOrder(Window window, List<Window> stack, Map<String, Window> after) {
        Window next = after.get(window.hash);

        if (window.order == null || next.order == null) {
            return false;
        }

        for (Window other : stack) {
            if (!window.display.equals(other.display)) {
                continue;
            }

            int prior = window.order.compareTo(other.order);
            int current = next.order.compareTo(after.get(other.hash).order);

            if (prior == 0
                    || current == 0
                    || (prior != current && Visibility.overlap(window.frame, other.frame))) {
                return false;
            }
        }

        return true;
    }

    /** The IDs of at most max windows, the topmost first; windows without an order come last. */
    static Set<String> topmost(List<Window> windows, int max) {
        List<Window> sorted = new ArrayList<>(windows);

        sorted.sort((a, b) ->
                Integer.compare(
                        a.order == null ? Integer.MAX_VALUE : a.order,
                        b.order == null ? Integer.MAX_VALUE : b.order));
        Set<String> kept = new HashSet<>();

        for (int i = 0; i < Math.min(max, sorted.size()); ++i) {
            kept.add(sorted.get(i).hash);
        }

        return kept;
    }
}

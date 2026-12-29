package com.voyemu.api;

import java.util.List;

/** The admitted platform binding, not properties supplied by a view, selects the dump source. */
enum ObserverSource {
    STOCK,
    FRAMEWORK,
    BRIDGE;

    static ObserverSource forPlatform(String platform) {
        if (!ObserverPlatform.QINGGAN11.equals(platform)) {
            return BRIDGE;
        }

        // Api30ViewObservation installs the verified writer in framework.jar, never in the
        // observer or the application. Do not select it from a dump marker or an app loader.
        try {
            Class.forName("com.voyemu.api.ViewDumpBridge", false, null);

            return FRAMEWORK;
        } catch (ClassNotFoundException | LinkageError | SecurityException unavailable) {
            return STOCK;
        }
    }

    boolean strictDisplay() {
        return this != BRIDGE;
    }

    // Keep the existing fence between a WMS candidate and an absent window, even when
    // the animator rules out rendering the candidate. A transparent window can take input.
    enum Participation {
        VISIBLE,
        INPUT_ONLY,
        UNKNOWN_INPUT,
        HIDDEN,
        NONE;

        boolean stacked() {
            return this == VISIBLE || this == INPUT_ONLY;
        }
    }

    Participation participation(ViewServer.Window window, int width, int height) {
        if (!strictDisplay()) {
            return Visibility.window(window, width, height)
                    ? Participation.VISIBLE
                    : Participation.NONE;
        }

        if (Boolean.TRUE.equals(window.obscured) || !Visibility.drawn(window)) {
            return Participation.NONE;
        }

        if (window.surfaceHidden
                || (window.surfaceTransparent && Boolean.FALSE.equals(window.touchable))) {
            return Participation.HIDDEN;
        }

        int[] frame = window.frame;

        if (frame == null || frame[2] < frame[0] || frame[3] < frame[1]) {
            return Participation.UNKNOWN_INPUT;
        }

        if (!Visibility.overlap(frame, new int[] {0, 0, width, height})) {
            return Participation.NONE;
        }

        return window.surfaceTransparent ? Participation.INPUT_ONLY : Participation.VISIBLE;
    }

    // Account for every stacked window not in the reported tree, whether WMS or the DUMP
    // root filter excluded it. Only an explicit flag in both samples rules out touch.
    List<List<Integer>> inputBlockers(
            java.util.Collection<ViewServer.Window> windows,
            java.util.Map<String, ViewServer.Window> after,
            java.util.Set<String> reported,
            int display,
            int width,
            int height) {
        List<List<Integer>> blockers = new java.util.ArrayList<>();

        if (!strictDisplay()) {
            return blockers;
        }

        for (ViewServer.Window window : windows) {
            if (window.display != null && window.display != display) {
                continue;
            }

            Participation role = participation(window, width, height);

            if (role == Participation.UNKNOWN_INPUT) {
                return null;
            }

            if (!role.stacked() || reported.contains(window.hash)) {
                continue;
            }

            ViewServer.Window next = after.get(window.hash);

            if (next == null) {
                return null;
            }

            if (Boolean.FALSE.equals(window.touchable) && Boolean.FALSE.equals(next.touchable)) {
                continue;
            }

            if (window.display == null || window.order == null || window.transformed) {
                return null;
            }

            int[] frame = window.frame;
            blockers.add(
                    java.util.Arrays.asList(
                            window.order,
                            Math.max(0, frame[0]),
                            Math.max(0, frame[1]),
                            Math.min(width, frame[2]),
                            Math.min(height, frame[3])));
        }

        return blockers;
    }

    boolean window(ViewServer.Window window, int width, int height) {
        return participation(window, width, height) == Participation.VISIBLE;
    }

    List<ViewDump.Node> parse(String dump, boolean truncated) {
        List<ViewDump.Node> nodes = truncated ? ViewDump.prefix(dump) : ViewDump.parse(dump);

        if (strictDisplay()) {
            for (ViewDump.Node node : nodes) {
                if (this == STOCK || !BridgeMetadata.writerRecord(node)) {
                    ViewDump.discardBridge(node);
                }
            }
        }

        return nodes;
    }

    boolean unchanged(
            String identity,
            java.util.Map<String, ViewServer.Window> before,
            java.util.Map<String, ViewServer.Window> after,
            java.util.Set<Integer> displays,
            java.util.Map<Integer, int[]> sizes) {
        if (strictDisplay()
                && (WindowMetadata.repeatedHeading(before, displays)
                        || WindowMetadata.repeatedHeading(after, displays))) {
            System.err.println("VOYEMU_UI_REJECTION window_identity_changed");

            return false;
        }

        boolean stable = identity.equals(WindowMetadata.identities(after, displays));

        if (!strictDisplay()) {
            return stable && visibilityChange(before, after, sizes) == null;
        }

        stable = stable || WindowMetadata.sameDisplayLists(identity, before, after, displays);
        String detail =
                stable
                        ? visibilityChange(before, after, sizes)
                        : WindowMetadata.rejectionDetail(before, after, displays);

        if (stable && detail == null) {
            detail = stackChange(before, after, displays, sizes);
        }

        if (detail != null) {
            // Record the first mismatch before the host can retry. Never log either inventory.
            System.err.println("VOYEMU_UI_REJECTION " + detail);
        }

        return stable && detail == null;
    }

    // LIST does not prove the WMS stack. Compare relative order, not global heading numbers:
    // an unrelated display or a hidden window may renumber every participating window.
    private String stackChange(
            java.util.Map<String, ViewServer.Window> before,
            java.util.Map<String, ViewServer.Window> after,
            java.util.Set<Integer> displays,
            java.util.Map<Integer, int[]> sizes) {
        List<ViewServer.Window> stack = new java.util.ArrayList<>();

        for (ViewServer.Window window : before.values()) {
            if (!WindowMetadata.inScope(window, displays)) {
                continue;
            }

            if (!after.containsKey(window.hash)) {
                return "window_identity_changed";
            }

            if (window.display == null || !participation(window, sizes).stacked()) {
                continue;
            }

            if (!WindowStack.stableOrder(window, stack, after)) {
                return "window_list_reordered";
            }

            stack.add(window);
        }

        return null;
    }

    // Mirror readWindows: an unassigned visible window affects completeness, not just nodes.
    private Participation participation(
            ViewServer.Window candidate, java.util.Map<Integer, int[]> sizes) {
        if (candidate.display == null) {
            return sizes.isEmpty()
                    ? Participation.NONE
                    : participation(candidate, Integer.MAX_VALUE, Integer.MAX_VALUE);
        }

        int[] size = sizes.get(candidate.display);

        return size == null ? Participation.NONE : participation(candidate, size[0], size[1]);
    }

    private String visibilityChange(
            java.util.Map<String, ViewServer.Window> before,
            java.util.Map<String, ViewServer.Window> after,
            java.util.Map<Integer, int[]> sizes) {
        for (ViewServer.Window previous : before.values()) {
            ViewServer.Window next = after.get(previous.hash);

            if (next == null) {
                continue;
            }

            // A visible window can start or stop blocking a lower candidate without moving.
            boolean touchChanged =
                    Boolean.TRUE.equals(previous.touchable) != Boolean.TRUE.equals(next.touchable);

            if (!strictDisplay() && !touchChanged) {
                continue;
            }

            Participation prior = participation(previous, sizes);
            Participation current = participation(next, sizes);

            if (prior.stacked() && current == prior && touchChanged) {
                return "window_participation_changed";
            }

            if (!strictDisplay() || prior == current) {
                continue;
            }

            if (Boolean.TRUE.equals(previous.obscured) != Boolean.TRUE.equals(next.obscured)) {
                return "window_obscured_changed";
            }

            if (Boolean.TRUE.equals(previous.drawn) != Boolean.TRUE.equals(next.drawn)) {
                return "window_drawn_changed";
            }

            // Participation changed. A more specific diagnosis is optional, rejection is not.
            return "window_participation_changed";
        }

        return null;
    }

    boolean visible(int[] clip) {
        return clip == null ? this == BRIDGE : Visibility.onScreen(clip);
    }
}

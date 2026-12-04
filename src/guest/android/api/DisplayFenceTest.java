package com.voyemu.api;

import java.util.Arrays;
import java.util.Collections;
import java.util.Map;

public final class DisplayFenceTest {
    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) {
        DisplayFence fence = new DisplayFence();
        Map<Integer, Long> primary = fence.sample(Arrays.asList(0));

        check(primary.size() == 1 && primary.get(0) == 0L, "the first generation is zero");
        check(fence.unchanged(primary), "an idle display changed");

        // The rear and the secondary screen change while the primary screen is read.
        check(fence.changed(5) == 1L && fence.changed(1) == 1L, "the first change counts");
        check(fence.unchanged(primary), "another display rejected the read of display 0");
        check(fence.generation(0) == 0L, "another display changed the generation of display 0");

        // The read display itself changes: the geometry of the read is no longer current.
        check(fence.changed(0) == 1L, "a change of the read display counts");
        check(!fence.unchanged(primary), "a changed read display passed the fence");
        Map<Integer, Long> fresh = fence.sample(Arrays.asList(0));
        check(fresh.get(0) == 1L && fence.unchanged(fresh), "a new sample sees the new generation");

        // A parallel read of both multimedia screens is fenced by both and by the rear screen
        // alone by neither.
        Map<Integer, Long> pair = fence.sample(Arrays.asList(0, 1));
        fence.changed(5);
        fence.changed(2);
        check(fence.unchanged(pair), "the rear display rejected a pair read");
        fence.changed(1);
        check(!fence.unchanged(pair), "a changed secondary display passed the pair fence");

        Map<Integer, Long> rear = fence.sample(Arrays.asList(5));
        fence.changed(0);
        check(fence.unchanged(rear), "the primary display rejected a rear read");
        check(fence.unchanged(fence.sample(Collections.emptyList())), "an empty sample changed");

        System.out.println("Display fence by read display passed");
    }
}

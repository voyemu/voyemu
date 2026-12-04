package com.voyemu.api;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

public final class DisplayFenceTest {
    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) {
        perDisplay();
        geometry();
        System.out.println("Display fence by read display and by geometry passed");
    }

    private static void perDisplay() {
        Map<Integer, String> displays = new HashMap<>();

        displays.put(0, "1920x720:0:1.5:primary");
        displays.put(1, "1920x720:0:1.5:secondary");
        displays.put(2, "1902x540:0:1.0:rear");
        displays.put(5, "1280x720:0:1.0:hud");
        DisplayFence fence = new DisplayFence(displays::get);
        DisplayFence.Sample primary = fence.sample(Arrays.asList(0));

        check(primary.generation(0) == 0L, "the first generation is zero");
        check(fence.unchanged(primary), "an idle display changed");

        // The rear and the secondary screen are added or removed while the primary screen is read.
        check(fence.changed(5) == 1L && fence.changed(1) == 1L, "the first change counts");
        check(fence.unchanged(primary), "another display rejected the read of display 0");
        check(fence.generation(0) == 0L, "another display changed the generation of display 0");

        // The read display itself is removed and added again.
        check(fence.changed(0) == 1L, "a change of the read display counts");
        check(!fence.unchanged(primary), "a changed read display passed the fence");
        DisplayFence.Sample fresh = fence.sample(Arrays.asList(0));
        check(fresh.generation(0) == 1L && fence.unchanged(fresh), "a new sample is current");

        // A parallel read of both multimedia screens is fenced by both and by the rear screen
        // alone by neither.
        DisplayFence.Sample pair = fence.sample(Arrays.asList(0, 1));
        fence.changed(5);
        fence.changed(2);
        check(fence.unchanged(pair), "the rear display rejected a pair read");
        fence.changed(1);
        check(!fence.unchanged(pair), "a changed secondary display passed the pair fence");

        DisplayFence.Sample rear = fence.sample(Arrays.asList(5));
        fence.changed(0);
        check(fence.unchanged(rear), "the primary display rejected a rear read");
        check(fence.unchanged(fence.sample(Collections.emptyList())), "an empty sample changed");
    }

    private static void geometry() {
        Map<Integer, String> displays = new HashMap<>();

        displays.put(0, "1920x720:0:1.5:primary");
        displays.put(1, "1920x720:0:1.5:secondary");
        DisplayFence fence = new DisplayFence(displays::get);
        fence.known(0);
        fence.known(1);
        DisplayFence.Sample read = fence.sample(Arrays.asList(0));

        // A power state, brightness or refresh rate event of the read display keeps its geometry.
        check(fence.updated(0) == 0L, "an equal geometry counted");
        check(fence.updated(0) == 0L, "a repeated equal geometry counted");
        check(fence.unchanged(read), "a change event without a new geometry rejected the read");

        // A new size of the read display rejects the read, as soon as it is visible and when its
        // event arrives.
        displays.put(0, "1080x720:0:1.5:primary");
        check(!fence.unchanged(read), "a new geometry passed the fence before its event");
        check(fence.updated(0) == 1L, "a new geometry did not count");
        check(!fence.unchanged(read), "a new geometry passed the fence after its event");

        // The display returns to its former geometry during a read: the generation still counts
        // the change that the read may have seen.
        DisplayFence.Sample second = fence.sample(Arrays.asList(1));
        displays.put(1, "1920x720:1:1.5:secondary");
        fence.updated(1);
        displays.put(1, "1920x720:0:1.5:secondary");
        check(fence.updated(1) == 2L, "a return to the former geometry did not count");
        check(!fence.unchanged(second), "a rotation and its return passed the fence");

        // An event of a display whose former geometry is unknown counts.
        displays.put(7, "800x480:0:1.0:other");
        check(fence.updated(7) == 1L, "an event without a known geometry did not count");

        // A display whose geometry cannot be read rejects the read.
        DisplayFence.Sample gone = fence.sample(Arrays.asList(0));
        displays.remove(0);
        check(!fence.unchanged(gone), "a display without geometry passed the fence");
        check(!fence.unchanged(fence.sample(Arrays.asList(0))), "an unknown geometry was current");
        check(fence.updated(0) == 2L, "a removed geometry did not count");
    }
}

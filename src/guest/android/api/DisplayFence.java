package com.voyemu.api;

import java.util.Collection;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * The change generation of every display by its ID. An observation is fenced by the displays it
 * reads only, as the window fence of {@link WindowMetadata#identities} covers the windows of those
 * displays: a change of another display, such as the rear screen during a primary read, shows
 * nothing on the read displays and does not reject the read.
 */
final class DisplayFence {
    private final Map<Integer, Long> generations = new ConcurrentHashMap<>();

    /** Records that one display changed and returns its new generation. */
    long changed(int displayId) {
        return generations.merge(displayId, 1L, Long::sum);
    }

    /** The generation of one display, zero until its first change. */
    long generation(int displayId) {
        return generations.getOrDefault(displayId, 0L);
    }

    /** The generations of the given displays now; a later {@link #unchanged} compares them. */
    Map<Integer, Long> sample(Collection<Integer> displayIds) {
        Map<Integer, Long> sample = new HashMap<>();

        for (Integer displayId : displayIds) {
            sample.put(displayId, generation(displayId));
        }

        return sample;
    }

    /** Whether every display of the sample kept the generation it had when it was taken. */
    boolean unchanged(Map<Integer, Long> sample) {
        for (Map.Entry<Integer, Long> entry : sample.entrySet()) {
            if (generation(entry.getKey()) != entry.getValue().longValue()) {
                return false;
            }
        }

        return true;
    }
}

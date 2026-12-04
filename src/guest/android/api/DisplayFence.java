package com.voyemu.api;

import java.util.Collection;
import java.util.HashMap;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.IntFunction;

/**
 * The change generation of every display by its ID. An observation is fenced by the displays it
 * reads only, as the window fence of {@link WindowMetadata#identities} covers the windows of those
 * displays: a change of another display, such as the rear screen during a primary read, shows
 * nothing on the read displays and does not reject the read.
 *
 * <p>A read reports the geometry of its displays: their size, rotation, density, name and unique
 * ID. A change event that leaves that geometry as it was, such as a change of the power state or of
 * the refresh rate, keeps the generation; an added or removed display and a display whose geometry
 * is unknown always change it. A read also compares the geometry of its displays at its end with
 * the geometry at its start, which covers a change whose event has not arrived yet.
 */
final class DisplayFence {
    /** The generations and geometries of the read displays when a read started. */
    static final class Sample {
        final Map<Integer, Long> generations = new HashMap<>();
        final Map<Integer, String> geometries = new HashMap<>();

        /** The generation of one display of the sample, zero for a display outside it. */
        long generation(int displayId) {
            return generations.getOrDefault(displayId, 0L);
        }
    }

    private final IntFunction<String> geometry;
    private final Map<Integer, Long> generations = new ConcurrentHashMap<>();
    private final Map<Integer, String> geometries = new ConcurrentHashMap<>();

    /** The geometry function returns the geometry of a display now, or null when it is unknown. */
    DisplayFence(IntFunction<String> geometry) {
        this.geometry = geometry;
    }

    /** Records the geometry of a display that exists when the observer starts. */
    synchronized void known(int displayId) {
        remember(displayId, geometry.apply(displayId));
    }

    /** Records that one display was added or removed and returns its new generation. */
    synchronized long changed(int displayId) {
        remember(displayId, geometry.apply(displayId));

        return generations.merge(displayId, 1L, Long::sum);
    }

    /**
     * Records a change event of one display and returns its generation, which changes only when the
     * geometry of the display differs from the recorded one or is unknown.
     */
    synchronized long updated(int displayId) {
        String now = geometry.apply(displayId);
        String before = remember(displayId, now);

        if (now != null && now.equals(before)) {
            return generation(displayId);
        }

        return generations.merge(displayId, 1L, Long::sum);
    }

    /** The generation of one display, zero until its first change. */
    long generation(int displayId) {
        return generations.getOrDefault(displayId, 0L);
    }

    /** The generations and geometries of the given displays now; {@link #unchanged} checks them. */
    Sample sample(Collection<Integer> displayIds) {
        Sample sample = new Sample();

        for (Integer displayId : displayIds) {
            sample.generations.put(displayId, generation(displayId));
            sample.geometries.put(displayId, geometry.apply(displayId));
        }

        return sample;
    }

    /**
     * Whether every display of the sample kept its generation and a known geometry equal to the one
     * it had when the sample was taken.
     */
    boolean unchanged(Sample sample) {
        for (Map.Entry<Integer, Long> entry : sample.generations.entrySet()) {
            int displayId = entry.getKey();
            String before = sample.geometries.get(displayId);

            if (generation(displayId) != entry.getValue().longValue()
                    || before == null
                    || !Objects.equals(before, geometry.apply(displayId))) {
                return false;
            }
        }

        return true;
    }

    // Stores the geometry of a display, or forgets it when it is unknown; returns the former one.
    private String remember(int displayId, String now) {
        return now == null ? geometries.remove(displayId) : geometries.put(displayId, now);
    }
}

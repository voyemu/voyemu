package com.voyemu.api;

/**
 * Keep the legacy API28 provider predicate; API30 admits exact observed names only. The rear screen
 * is a provider display too and never the secondary one.
 */
final class SecondaryDisplay {
    static final String REAR = "virtual:com.android.emulator.multidisplay:1234563";
    static final String SECONDARY = "virtual:com.android.emulator.multidisplay:1234562";

    static boolean matches(int api, int id, String name, String uniqueId) {
        return matches(api, id, name) && !REAR.equals(uniqueId);
    }

    /** A duplicate role stays unavailable for the entire enumeration, regardless of order. */
    static final class Selection {
        private final boolean[] seen = new boolean[3];
        private final boolean[] ambiguous = new boolean[3];

        private final boolean requireIdentity;

        Selection(ObserverSource source) {
            requireIdentity = source.strictDisplay();
        }

        int add(int api, int id, String name, String uniqueId) {
            int slot;

            if (id == 0) {
                slot = 0;
            } else if (id > 0 && REAR.equals(uniqueId)) {
                slot = 2;
            } else if (id > 0
                    && matches(api, id, name, uniqueId)
                    && (!requireIdentity || SECONDARY.equals(uniqueId))) {
                slot = 1;
            } else {
                return -1;
            }

            ambiguous[slot] = seen[slot];
            seen[slot] = true;

            return slot;
        }

        boolean ambiguous(int slot) {
            return ambiguous[slot];
        }
    }

    static boolean matches(int api, int id, String name) {
        if (api == 28) {
            return id != 0 && name != null && name.contains("Emulator2D");
        }

        return api == 30
                && id > 0
                && ("Emulator2D".equals(name) || "Emulator 2D Display".equals(name));
    }
}

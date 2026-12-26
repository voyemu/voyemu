package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;

/**
 * The verified originals directory of one profile, as the OEM dispatcher passes it: the argument
 * "PROFILE::DIRECTORY" of a SOURCE case, resolved from the operator-selected fetch kit or originals
 * directory. Without the argument the tests keep the imported originals of the plain CI library; an
 * explicitly selected kit is never replaced by that fallback: a missing, wrong, conflicting or lost
 * explicit directory fails the test instead of reading the imports.
 */
final class OemSources {
    private static final String LABEL = "::";

    private OemSources() {}

    /** The verified originals directory of PROFILE: the dispatcher argument or the import. */
    static Path originals(String[] args, Path root, String profile) {
        String label = profile + LABEL;
        Path explicit = null;
        boolean labeled = false;

        for (String arg : args == null ? new String[0] : args) {
            labeled |= arg.contains(LABEL);

            if (arg.startsWith(label)) {
                if (explicit != null) {
                    throw new AssertionError(
                            "Conflicting source directories of " + profile + ": " + arg);
                }

                explicit = Path.of(arg.substring(label.length()));
            }
        }

        if (explicit != null) {
            if (!"originals".equals(explicit.getFileName().toString())) {
                throw new AssertionError("Not an originals directory: " + explicit);
            }

            if (!Files.isDirectory(explicit)) {
                throw new AssertionError("Lost source directory of " + profile + ": " + explicit);
            }

            return explicit;
        }

        if (labeled
                || !System.getenv().getOrDefault("VOYEMU_FETCH_ROOT", "").isEmpty()
                || !System.getenv().getOrDefault("VOYEMU_ORIGINALS_DIR", "").isEmpty()) {
            throw new AssertionError(
                    "Explicit source directory of " + profile + " required in the selected mode");
        }

        return selected(root, profile);
    }

    /**
     * The originals directory of PROFILE for a direct caller without labeled dispatcher arguments:
     * the exact payload originals directory of VOYEMU_ORIGINALS_DIR, or the kit library of
     * VOYEMU_FETCH_ROOT, or the imported originals of CI without any selection. An explicit
     * selection is returned in place, never replaced by the imported copies; the caller verifies
     * the input pins itself.
     */
    static Path selected(Path root, String profile) {
        String exact = System.getenv("VOYEMU_ORIGINALS_DIR");

        if (exact != null && !exact.isEmpty()) {
            return Path.of(exact);
        }

        String library = System.getenv("VOYEMU_FETCH_ROOT");

        if (library != null && !library.isEmpty()) {
            return Path.of(library).resolve(profile).resolve("payload").resolve("originals");
        }

        return root.resolve(".local/profiles/" + profile).resolve("originals");
    }

    /** Direct callers may supply a positional path instead of dispatcher labels. */
    static Path override(String[] args, int index) {
        String[] plain = positional(args);

        if (plain.length <= index) {
            return null;
        }

        if (args.length != index + 1 || plain[index].isEmpty()) {
            throw new AssertionError("Conflicting or empty OEM source override");
        }

        return Path.of(plain[index]);
    }

    /** The plain arguments of a case: every labeled source argument is passed separately. */
    static String[] positional(String[] args) {
        var plain = new java.util.ArrayList<String>();

        for (String arg : args) {
            if (!arg.contains(LABEL)) {
                plain.add(arg);
            }
        }

        return plain.toArray(new String[0]);
    }
}

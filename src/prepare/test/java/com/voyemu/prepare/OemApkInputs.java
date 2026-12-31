package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;
import java.util.TreeMap;

/** Shared inputs for producer tests, with no import or fallback for an explicit fetch. */
final class OemApkInputs {
    private OemApkInputs() {}

    static Path runtimeLibrary(Path root, String pin) {
        if (!pin.matches("[0-9a-f]{64}")) {
            throw new AssertionError("Invalid runtime pin");
        }

        return root.resolve(".local/toolchains/android-native-" + pin + ".elf");
    }

    static Path runtimeHandoff(Path work, Path runtime) throws Exception {
        Path named = Files.createTempDirectory(work, "native-").resolve("libqg_runtime.so");

        return Files.copy(runtime, named);
    }

    static Path androidPlatform(Path root) throws Exception {
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        String sha = Json.str(Json.obj(Json.obj(manifest, "sdk"), "platformJar"), "sha256");
        Path file = root.resolve(".local/toolchains/jar-" + sha + ".jar");

        NativeCore.pinned(file, sha);

        return file;
    }

    static Path toolsRequest(Path root, Path work) throws Exception {
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        var signing = Json.obj(Json.obj(manifest, "signing"), "platform");
        Path tools = root.resolve(".local/toolchains").toRealPath();
        Path platform = androidPlatform(root);

        var selected =
                Map.of(
                        "sdk",
                        tools.resolve("native-sdk").toString(),
                        "platform",
                        Map.of("file", platform.toString()),
                        "signing",
                        Map.of(
                                "key",
                                signingInput(tools, Json.obj(signing, "key")).toString(),
                                "certificate",
                                signingInput(tools, Json.obj(signing, "cert")).toString()));

        return Files.writeString(
                work.resolve("tools-request.json"), Json.write(Map.of("tools", selected)));
    }

    static Path signingInput(Path tools, Map<String, Object> pin) throws Exception {
        String sha = Json.str(pin, "sha256");
        Path file = tools.resolve("archive-" + sha + ".blob");

        if (!FilesSupport.hash(file).equals(sha)) {
            throw new AssertionError("Wrong signing input");
        }

        return file;
    }

    /**
     * The profile ID of the explicitly selected VOYEMU_ORIGINALS_DIR kit, or null without an exact
     * selection. A case of another profile skips itself instead of reading the imports.
     */
    static String selectedProfileId() {
        String exact = System.getenv("VOYEMU_ORIGINALS_DIR");

        if (exact == null || exact.isEmpty()) {
            return null;
        }

        return Path.of(exact).getParent().getParent().getFileName().toString();
    }

    static Path originals(Path root, ProfileRegistry.Profile profile) throws Exception {
        // The shared OEM input selection: the exact payload originals directory of
        // VOYEMU_ORIGINALS_DIR, or the fetched kit library of VOYEMU_FETCH_ROOT, or the imported
        // originals of CI without any selection. An explicit selection is bound in place and
        // never replaced by a fallback to the imported copies; its fetch manifest must name this
        // profile and pin every original the profile defines.
        String exact = System.getenv("VOYEMU_ORIGINALS_DIR");

        if (exact != null && !exact.isEmpty()) {
            return exactOriginals(Path.of(exact), profile);
        }

        String library = System.getenv("VOYEMU_FETCH_ROOT");

        if (library != null && !library.isEmpty()) {
            return libraryOriginals(Path.of(library).toRealPath(), profile);
        }

        return root.resolve(".local/profiles").resolve(profile.id()).resolve("originals");
    }

    private static Path exactOriginals(Path requested, ProfileRegistry.Profile profile)
            throws Exception {
        if (!requested.isAbsolute()
                || !requested.normalize().equals(requested)
                || !"originals".equals(requested.getFileName().toString())
                || !"payload".equals(requested.getParent().getFileName().toString())) {
            throw new AssertionError("Exact payload originals directory required: " + requested);
        }

        // Resolve the operator-selected root once: an ancestor link above the kit, such as /data,
        // canonicalizes, while symbolic links inside the canonical tree stay rejected.
        Path originals = requested.toRealPath();

        if (!"originals".equals(originals.getFileName().toString())
                || !"payload".equals(originals.getParent().getFileName().toString())
                || !profile.id()
                        .equals(originals.getParent().getParent().getFileName().toString())) {
            throw new AssertionError("Exact payload originals directory required: " + requested);
        }

        return verifiedKit(originals.getParent().getParent(), profile);
    }

    private static Path libraryOriginals(Path library, ProfileRegistry.Profile profile)
            throws Exception {
        return verifiedKit(Storage.confined(library, profile.id()), profile);
    }

    private static Path verifiedKit(Path kit, ProfileRegistry.Profile profile) throws Exception {
        var fetch = Json.object(Json.parse(Files.readString(Storage.confined(kit, "fetch.json"))));

        if (Json.integer(fetch, "schema") != 1
                || !"voyemu-prepared-profile".equals(fetch.get("format"))
                || !profile.id().equals(fetch.get("profile"))) {
            throw new AssertionError("Wrong fetch profile");
        }

        verifyPins(profile, fetch);

        return Storage.confined(kit, "payload/originals");
    }

    private static void verifyPins(ProfileRegistry.Profile profile, Map<String, Object> fetch)
            throws Exception {
        var pins = new TreeMap<String, Object>();

        for (Object item : Json.list(fetch.get("files"))) {
            var file = Json.object(item);

            if ("android-original".equals(file.get("role"))
                    && pins.put(Json.str(file, "path"), file) != null) {
                throw new AssertionError("Duplicate fetch input");
            }
        }

        for (var value : Inputs.definitions(profile).values()) {
            var spec = Json.object(value);

            if (spec.get("sha256") instanceof String sha) {
                var file = Json.obj(pins, "originals/" + Json.str(spec, "file"));

                if (!sha.equals(file.get("sha256"))
                        || !spec.get("bytes").equals(file.get("bytes"))) {
                    throw new AssertionError("Fetch pin mismatch: " + spec.get("file"));
                }
            }
        }
    }
}

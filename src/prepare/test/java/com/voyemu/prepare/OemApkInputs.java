package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;
import java.util.TreeMap;

/** Shared inputs for producer tests, with no import or fallback for an explicit fetch. */
final class OemApkInputs {
    private OemApkInputs() {}

    static Path toolsRequest(Path root, Path work) throws Exception {
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        var signing = Json.obj(Json.obj(manifest, "signing"), "platform");
        Path tools = root.resolve(".local/toolchains").toRealPath();
        Path platform = tools.resolve("java-sdk/platforms/android-34/android.jar");

        NativeCore.pinned(
                platform, Json.str(Json.obj(Json.obj(manifest, "sdk"), "platformJar"), "sha256"));
        var selected =
                Map.of(
                        "sdk",
                        tools.resolve("java-sdk").toString(),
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
        Path file = tools.resolve("downloads/native/" + sha + ".blob");

        if (!FilesSupport.hash(file).equals(sha)) {
            throw new AssertionError("Wrong signing input");
        }

        return file;
    }

    static Path originals(Path root, ProfileRegistry.Profile profile) throws Exception {
        String library = System.getenv("VOYEMU_FETCH_ROOT");

        if (library == null) {
            return root.resolve(".local/profiles").resolve(profile.id()).resolve("originals");
        }

        Path kit = Storage.confined(Path.of(library), profile.id());
        var fetch = Json.object(Json.parse(Files.readString(Storage.confined(kit, "fetch.json"))));

        if (Json.integer(fetch, "schema") != 1
                || !"voyemu-prepared-profile".equals(fetch.get("format"))
                || !profile.id().equals(fetch.get("profile"))) {
            throw new AssertionError("Wrong fetch profile");
        }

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

        return kit.resolve("payload/originals");
    }
}

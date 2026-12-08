package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.TreeMap;

/**
 * A component that a profile shares from profiles/common* is resolved through the same rule as the
 * C++ profile reader when the helper reads it, so preparation and the launcher agree on the path of
 * a shared recipe wrapper.
 */
public final class SharedComponentPathTest {
    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toRealPath();

        Files.createDirectories(root.resolve("profiles/fixture"));
        Files.createDirectories(root.resolve("profiles/common-fixture/components/shared"));
        Files.createDirectories(root.resolve("profiles/fixture/components/own"));
        Files.writeString(
                root.resolve("profiles/common-fixture/components/shared/component.json"),
                Json.write(Map.of("type", "apk", "minSdk", 30, "targetSdk", 30)) + "\n");
        Files.writeString(
                root.resolve("profiles/fixture/components/own/component.json"),
                Json.write(Map.of("type", "apk", "minSdk", 30, "targetSdk", 30)) + "\n");
        Map<String, Object> components =
                Map.of(
                        "shared", "voyemu/profiles/common-fixture/components/shared",
                        "own", "components/own");
        Map<String, Object> data = new LinkedHashMap<>();
        data.put("schema", 1);
        data.put("components", components);
        var profile =
                new ProfileRegistry.Profile(
                        "fixture",
                        "test",
                        data,
                        "voyemu/profiles/fixture/",
                        root.resolve("profiles/fixture"));
        PreparationMain.PinnedInput pinned = (path, sha256) -> path;
        // An apk wrapper is read and skipped, so any failure here is the resolution of its path.
        Map<String, Path> result =
                PreparationMain.nativeComponentOutputs(new TreeMap<>(), profile, root, pinned);
        check(result.isEmpty(), "a non-native shared component produced a native output");
    }
}

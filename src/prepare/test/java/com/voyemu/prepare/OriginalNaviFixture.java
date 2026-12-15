package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;

/** Resolved source profile of one Navi build target, as the launcher hands it to the helper. */
final class OriginalNaviFixture {
    private OriginalNaviFixture() {}

    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    static Map<String, Object> resolved(Path root, String profile, String target) throws Exception {
        var data =
                new HashMap<String, Object>(
                        Json.object(
                                Json.parse(
                                        Files.readString(
                                                root.resolve(
                                                        "profiles/"
                                                                + profile
                                                                + "/profile.json")))));

        data.remove("targets");
        data.remove("recipe");
        check(profile.equals(data.get("id")), "profile id differs");
        check(
                Boolean.TRUE.equals(Json.obj(data, "features").get("original_navi")),
                "profile must enable original Navi");

        if (target.equals("arm")) {
            data.put(
                    "target",
                    new LinkedHashMap<>(
                            Map.of("name", "arm", "guestAbi", "arm64-v8a", "preparation", "sdk")));
        } else if (target.equals("x86")) {
            data.put(
                    "android",
                    new LinkedHashMap<>(
                            Json.object(
                                    Json.parse(
                                            Files.readString(
                                                    root.resolve(
                                                            "profiles/common/android-bases/android-30-x86_64.json"))))));
            data.put(
                    "target",
                    new LinkedHashMap<>(
                            Map.of(
                                    "name",
                                    "x86",
                                    "guestAbi",
                                    "x86_64",
                                    "preparation",
                                    "sdk",
                                    "androidBase",
                                    "android-30-x86_64",
                                    "oemRecipeAbi",
                                    "arm64-v8a")));
        } else {
            throw new AssertionError("unknown target " + target);
        }

        return data;
    }
}

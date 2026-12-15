package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class OriginalNaviRecipesTest {
    static final class Target implements Recipes.Target {
        String pin;
        boolean derived = true;
        int validate, apply;

        Target(String p) {
            pin = p;
        }

        @Override
        public int api() {
            return 30;
        }

        @Override
        public String abi() {
            return "arm64-v8a";
        }

        @Override
        public String profile() {
            return "free-11-chinese-20260731-7.3.1";
        }

        @Override
        public Path work() {
            return Path.of(".");
        }

        @Override
        public Path output() {
            return Path.of(".");
        }

        @Override
        public Map<String, Path> uses() {
            return Map.of();
        }

        @Override
        public String originalSha256() {
            return pin;
        }

        @Override
        public boolean derivedInput() {
            return derived;
        }

        @Override
        public void addDex(String s) {
            throw new AssertionError();
        }

        @Override
        public void putEntry(Path p, String s) {
            throw new AssertionError();
        }

        @Override
        public void removeEntry(String s) {
            throw new AssertionError();
        }

        @Override
        public void useLibraries(List<String> s) {
            throw new AssertionError();
        }

        @Override
        public void guardOriginalNaviEgl(boolean b) {
            if (b) {
                apply++;
            } else {
                validate++;
            }
        }

        @Override
        public void guardOriginalNaviLibraries(boolean b) {
            if (b) {
                apply++;
            } else {
                validate++;
            }
        }
    }

    static void check(boolean b) {
        if (!b) {
            throw new AssertionError();
        }
    }

    private static boolean sdk(
            Map<String, Object> data, String abi, String type, String input, int api) {
        var profile = new ProfileRegistry.Profile("fixture", "", data, "");
        var patch =
                new PatchTarget.Patch(
                        profile, api, abi, null, type, input, null, null, null, Map.of(), Map.of(),
                        null, Map.of(), List.of(), Map.of());

        return new PatchTarget(patch, Path.of("."), Map.of(), true).originalNaviSdkJar(input);
    }

    private static void sdkTargets() throws Exception {
        var data = new HashMap<String, Object>();

        data.put("platform", "qinggan11");
        data.put("board", "8155");
        data.put("features", Map.of("original_navi", true));
        String arm = "arm64-v8a", x86 = "x86_64", input = "component:view-observation";
        data.put("android", Map.of("package", "system-images;android-30;default;" + arm));
        check(sdk(data, arm, "jar", input, 30));
        data.put("target", Map.of("name", "arm", "preparation", "sdk", "guestAbi", arm));
        check(sdk(data, arm, "jar", input, 30));
        var android =
                new HashMap<>(
                        Json.object(
                                Json.parse(
                                        Files.readString(
                                                Path.of(
                                                        "profiles/common/android-bases/android-30-x86_64.json")))));
        data.put("android", android);
        check(!sdk(data, arm, "jar", input, 30));
        data.remove("target");
        check(!sdk(data, x86, "jar", input, 30));
        var target =
                new HashMap<>(
                        Map.of(
                                "name",
                                "x86",
                                "guestAbi",
                                x86,
                                "preparation",
                                "sdk",
                                "androidBase",
                                "android-30-x86_64",
                                "oemRecipeAbi",
                                arm));
        data.put("target", target);
        check(sdk(data, x86, "jar", input, 30));
        check(!sdk(data, x86, "apk", input, 30));
        check(!sdk(data, x86, "jar", "original:QGAPI", 30));
        check(!sdk(data, x86, "jar", input, 28));

        for (String key : List.of("guestAbi", "preparation", "androidBase", "oemRecipeAbi")) {
            String saved = target.put(key, "foreign");
            check(!sdk(data, x86, "jar", input, 30));
            target.put(key, saved);
        }

        var bridge = android.put("native_bridge", "other");
        check(!sdk(data, x86, "jar", input, 30));
        android.remove("native_bridge");
        check(!sdk(data, x86, "jar", input, 30));
        android.put("native_bridge", bridge);
        data.put("features", Map.of());
        check(!sdk(data, x86, "jar", input, 30));

        for (String profile :
                List.of("free-11-chinese-20250710-6.11.1", "free-11-chinese-20260731-7.3.1")) {
            var raw =
                    new HashMap<String, Object>(
                            Json.object(
                                    Json.parse(
                                            Files.readString(
                                                    Path.of(
                                                            "profiles",
                                                            profile,
                                                            "profile.json")))));
            var armData = new HashMap<>(raw);
            armData.remove("targets");
            armData.remove("recipe");
            armData.put("target", Map.of("name", "arm", "guestAbi", arm, "preparation", "sdk"));
            check(sdk(armData, arm, "jar", input, 30));
            check(sdk(armData, arm, "jar", "android:/system/framework/services.jar", 30));

            var x86Data = new HashMap<>(raw);
            x86Data.remove("targets");
            x86Data.remove("recipe");
            x86Data.put("android", android);
            x86Data.put("target", target);
            check(sdk(x86Data, x86, "jar", input, 30));
            check(sdk(x86Data, x86, "jar", "android:/system/framework/services.jar", 30));
            check(!sdk(x86Data, arm, "jar", input, 30));
        }
    }

    public static void main(String[] args) throws Exception {
        sdkTargets();

        for (String name : List.of("original-navi-egl.json", "original-navi-libraries.json")) {
            Path p = Path.of("profiles/common-qinggan-11/patches", name);
            Map<String, Object> m = new HashMap<>(Json.object(Json.parse(Files.readString(p))));
            m.put("sourceSha256", "a".repeat(64));
            check(Json.list(Json.obj(m, "constants").get("original_sha256_allowlist")).isEmpty());
            Target t = new Target("0".repeat(64));
            Recipes.validateApi30(name, m, t);
            check(t.validate == 1 && t.apply == 0);
            Recipes.apply(name, m, t);
            check(t.validate == 2 && t.apply == 1);
            t.derived = false;

            try {
                Recipes.apply(name, m, t);
                throw new AssertionError("unpinned original input accepted");
            } catch (Failure expected) {
                // Rejection is the expected outcome.
            }
        }

        String name = "original-navi-sdk-libraries.json";
        Path p = Path.of("profiles/common-qinggan-11/patches", name);
        Map<String, Object> m = new HashMap<>(Json.object(Json.parse(Files.readString(p))));
        m.put("sourceSha256", "a".repeat(64));
        List<Object> pins = Json.list(Json.obj(m, "constants").get("original_sha256_allowlist"));
        check(pins.size() == 1);
        Target t = new Target((String) pins.get(0));
        t.derived = false;
        Recipes.validateApi30(name, m, t);
        check(t.validate == 1 && t.apply == 0);
        Recipes.apply(name, m, t);
        check(t.validate == 2 && t.apply == 1);
        t.derived = true;

        try {
            Recipes.apply(name, m, t);
            throw new AssertionError("SDK services input claimed derived");
        } catch (Failure expected) {
            // Rejection is the expected outcome.
        }

        t.derived = false;
        t.pin = "0".repeat(64);

        try {
            Recipes.apply(name, m, t);
            throw new AssertionError("wrong SDK services pin accepted");
        } catch (Failure expected) {
            // Rejection is the expected outcome.
        }

        System.out.println("PASS inactive recipe dispatch and unpinned original input negatives");
    }
}

package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * The shared Original Navi preparation chain for both Free firmware versions and both resolved
 * Android 11 SDK targets: real framework and services images drive view observation, EGL, the
 * secondary navigation and shared-library operations, twice with identical bytes, and a real target
 * outside the verified capabilities is rejected before the transformation.
 */
public final class OriginalNaviMatrixTest {
    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private record Result(Map<String, String> hashes, Map<String, Path> paths) {}

    private static Set<String> classes(byte[] dex) {
        Set<String> names = new TreeSet<>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            names.add(type.getType());
        }

        return names;
    }

    private static void audit(Path jar, Set<String> expected, boolean checkHidden)
            throws Exception {
        var entries = NativeCore.entries(jar);
        Set<String> all = new TreeSet<>();
        var dexEntries =
                entries.keySet().stream()
                        .filter(name -> name.matches("classes(?:[2-9]|[1-9][0-9]+)?\\.dex"))
                        .sorted()
                        .toList();

        check(!dexEntries.isEmpty(), "No DEX slots in " + jar);

        for (String name : dexEntries) {
            byte[] raw = entries.get(name);

            if (checkHidden) {
                check(!OriginalNaviLibrariesGuard.hidden(raw), "Hidden API table in " + name);
            }

            for (String descriptor : classes(raw)) {
                check(all.add(descriptor), "Duplicate DEX class across slots: " + descriptor);
            }
        }

        for (String required : expected) {
            check(all.contains(required), "Missing expected class " + required + " in " + jar);
        }
    }

    private static List<String> references(Map<String, Object> data) throws Exception {
        var references = new ArrayList<String>();

        references.add("component:view-observation");

        if (Json.obj(data, "patches").containsKey("api30-secondary-navigation")) {
            references.add("patched:api30-secondary-navigation");
        }

        references.add("patched:original-navi-framework");
        references.add("patched:original-navi-services");

        return references;
    }

    private record Sdk(Path platform, Path framework, Path services) {}

    private static Result runOnce(
            Path root,
            Sdk sdk,
            String profileId,
            Map<String, Object> data,
            Path stage,
            String build,
            List<String> references)
            throws Exception {
        var profile =
                new ProfileRegistry.Profile(
                        profileId, "", data, "voyemu/profiles/" + profileId + "/", root);
        var tools =
                new Toolchains(
                        null,
                        Map.of(),
                        root.resolve(".local/toolchains/native-sdk"),
                        null,
                        null,
                        sdk.platform());
        var artifacts =
                new Artifacts(
                        new Artifacts.PatchedProfile(
                                profile, ProfileRegistry.patchMetadata(profile)),
                        null,
                        tools,
                        root.resolve("profiles/" + profileId),
                        stage.resolve(build),
                        path ->
                                switch (path) {
                                    case "/system/framework/framework.jar" -> sdk.framework();
                                    case "/system/framework/services.jar" -> sdk.services();
                                    default ->
                                            throw new AssertionError(
                                                    "Unexpected Android read: " + path);
                                },
                        line -> {});
        var hashes = new LinkedHashMap<String, String>();
        var paths = new LinkedHashMap<String, Path>();

        for (String reference : references) {
            Path output = artifacts.resolve(reference);

            paths.put(reference, output);
            hashes.put(reference, FilesSupport.hash(output));
        }

        return new Result(hashes, paths);
    }

    private static void rejected(
            Path root, Sdk sdk, String profileId, Map<String, Object> data, Path stage, String name)
            throws Exception {
        boolean denied = false;
        String code = "accepted";

        try {
            runOnce(
                    root,
                    sdk,
                    profileId,
                    data,
                    stage.resolve("negative-" + name),
                    "work",
                    List.of("component:view-observation", "patched:original-navi-framework"));
        } catch (Failure expected) {
            code = expected.code;
            denied =
                    "ORIGINAL_NAVI_EGL".equals(expected.code)
                            || "PROFILE_INVALID".equals(expected.code);
        }

        check(denied, "Unsupported target result for " + name + ": " + code);
    }

    public static void main(String[] args) throws Exception {
        check(
                args.length == 7,
                "ROOT PLATFORM PROFILE TARGET FRAMEWORK_JAR SERVICES_JAR STAGE required");
        Path root = Path.of(args[0]).toRealPath(),
                platform = Path.of(args[1]).toRealPath(),
                framework = Path.of(args[4]).toRealPath(),
                services = Path.of(args[5]).toRealPath(),
                stage = Path.of(args[6]).toAbsolutePath();
        var sdk = new Sdk(platform, framework, services);
        String profileId = args[2], target = args[3];
        Files.createDirectories(stage);
        var data = OriginalNaviFixture.resolved(root, profileId, target);
        var references = references(data);
        var first = runOnce(root, sdk, profileId, data, stage, "first", references);
        var second = runOnce(root, sdk, profileId, data, stage, "second", references);
        check(
                first.hashes().equals(second.hashes()),
                "Two Original Navi builds differ: " + first.hashes() + " vs " + second.hashes());
        var frameworkOut = first.paths().get("patched:original-navi-framework");
        var servicesOut = first.paths().get("patched:original-navi-services");

        check(
                !FilesSupport.hash(frameworkOut).equals(FilesSupport.hash(framework)),
                "EGL framework equals the clean SDK framework");
        check(
                !FilesSupport.hash(servicesOut).equals(FilesSupport.hash(services)),
                "Navi services equal the clean SDK services");
        audit(
                frameworkOut,
                Set.of(
                        "Ljavax/microedition/khronos/egl/EGLContext;",
                        "Lcom/voyemu/egl/ScopedEgl;",
                        "Lcom/voyemu/egl/ScopedEglHook;",
                        "Lcom/voyemu/navi/OwnContext;"),
                false);
        var requiredServices = new TreeSet<String>();
        requiredServices.add("Lcom/android/server/pm/parsing/library/QgLibraries;");
        requiredServices.add(
                "Lcom/android/server/pm/parsing/library/PackageBackwardCompatibility;");

        if (Boolean.TRUE.equals(Json.obj(data, "features").get("usb_test_volume_visibility"))) {
            requiredServices.add("Lcom/voyemu/storage/UsbMountVisibility;");
        }

        audit(servicesOut, requiredServices, true);

        if (first.paths().containsKey("patched:api30-secondary-navigation")) {
            audit(first.paths().get("patched:api30-secondary-navigation"), Set.of(), true);
            check(
                    !first.hashes()
                            .get("patched:api30-secondary-navigation")
                            .equals(FilesSupport.hash(services)),
                    "Secondary navigation services equal the clean SDK services");
        }

        var noFeature = OriginalNaviFixture.resolved(root, profileId, target);
        var features = new java.util.HashMap<String, Object>(Json.obj(noFeature, "features"));
        features.remove("original_navi");
        noFeature.put("features", features);
        rejected(root, sdk, profileId, noFeature, stage, "feature");
        data = OriginalNaviFixture.resolved(root, profileId, target);
        data.put("platform", "passion");
        rejected(root, sdk, profileId, data, stage, "platform");

        if (target.equals("x86")) {
            for (String key : List.of("guestAbi", "preparation", "androidBase", "oemRecipeAbi")) {
                var mutated = OriginalNaviFixture.resolved(root, profileId, target);
                var targetMap =
                        new java.util.HashMap<String, Object>(Json.object(mutated.get("target")));
                targetMap.put(key, "foreign");
                mutated.put("target", targetMap);
                rejected(root, sdk, profileId, mutated, stage, "target-" + key);
            }

            var bridge = OriginalNaviFixture.resolved(root, profileId, target);
            var bridgeAndroid =
                    new java.util.HashMap<String, Object>(Json.object(bridge.get("android")));
            bridgeAndroid.put("native_bridge", "other");
            bridge.put("android", bridgeAndroid);
            rejected(root, sdk, profileId, bridge, stage, "bridge");

            var absentBridge = OriginalNaviFixture.resolved(root, profileId, target);
            var absentAndroid =
                    new java.util.HashMap<String, Object>(Json.object(absentBridge.get("android")));
            absentAndroid.remove("native_bridge");
            absentBridge.put("android", absentAndroid);
            rejected(root, sdk, profileId, absentBridge, stage, "no-bridge");
        } else {
            var bridge = OriginalNaviFixture.resolved(root, profileId, target);
            var bridgeAndroid =
                    new java.util.HashMap<String, Object>(Json.object(bridge.get("android")));
            bridgeAndroid.put("native_bridge", "android-30-x86_64");
            bridge.put("android", bridgeAndroid);
            rejected(root, sdk, profileId, bridge, stage, "arm-bridge");

            var base = OriginalNaviFixture.resolved(root, profileId, target);
            var baseTarget = new java.util.HashMap<String, Object>(Json.object(base.get("target")));
            baseTarget.put("androidBase", "android-30-x86_64");
            base.put("target", baseTarget);
            rejected(root, sdk, profileId, base, stage, "arm-base");
        }

        System.out.println(
                "PASS Original Navi matrix "
                        + profileId
                        + "/"
                        + target
                        + " view observation, EGL, secondary and libraries: "
                        + first.hashes());
    }
}

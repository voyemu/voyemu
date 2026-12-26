package com.voyemu.prepare;

import com.android.apksig.ApkVerifier;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;

/** Actual producer output contract, not a synthetic readiness receipt. */
public final class Api30PreparedApkTest {
    public static void main(String[] args) throws Exception {
        if (args.length != 4 || args[2].equals(args[3])) {
            throw new IllegalArgumentException(
                    "ROOT WORK EMBEDDED_VEHICLE_PROFILE EXTERNAL_VEHICLE_PROFILE");
        }

        Path root = Path.of(args[0]).toRealPath(), work = Path.of(args[1]).toRealPath();
        AudioPolicyGuard.useHelperSource(root.resolve(AudioPolicyGuard.HELPER_DIRECTORY));
        // The exact selections of VOYEMU_ORIGINALS_DIR bind one profile; a case of another profile
        // skips itself instead of reading the imported copies.
        String bound = OemApkInputs.selectedProfileId();
        int checked = 0;

        for (String id : List.of(args[2], args[3])) {
            if (bound != null && !bound.equals(id)) {
                System.out.println("SKIP " + id + ": the selected kit is not this profile");
                continue;
            }

            var profile = new ProfileRegistry(root, id).get(id);

            if (externalVehicle(profile) != id.equals(args[3])
                    || !profile.originalNavi()
                    || !usbVisibility(profile)) {
                throw new AssertionError("Unexpected OEM profile layout: " + id);
            }

            checkProfile(root, work.resolve(id), profile);
            checked++;
        }

        if (checked == 0) {
            System.exit(77);
        }
    }

    private static boolean usbVisibility(ProfileRegistry.Profile profile) {
        return Boolean.TRUE.equals(
                Json.obj(profile.data(), "features").get("usb_test_volume_visibility"));
    }

    private static boolean externalVehicle(ProfileRegistry.Profile profile) {
        return Inputs.definitions(profile).containsKey("QGVehicle");
    }

    static Toolchains toolchain(Path root, Path tools, Storage storage) throws Exception {
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        var signing = Json.obj(Json.obj(manifest, "signing"), "platform");
        Path platform = tools.resolve("java-sdk/platforms/android-34/android.jar");

        if (!FilesSupport.hash(platform)
                .equals(Json.str(Json.obj(Json.obj(manifest, "sdk"), "platformJar"), "sha256"))) {
            throw new AssertionError("Wrong Android platform");
        }

        return new Toolchains(
                storage,
                manifest,
                tools.resolve("java-sdk"),
                OemApkInputs.signingInput(tools, Json.obj(signing, "key")),
                OemApkInputs.signingInput(tools, Json.obj(signing, "cert")),
                platform);
    }

    private static void checkProfile(Path root, Path work, ProfileRegistry.Profile profile)
            throws Exception {
        checkInstallGraph(profile);
        checkGraphMutations(profile);
        Path originals = OemApkInputs.originals(root, profile);
        Path recipe = root.resolve("profiles").resolve(profile.id());
        Path tools = root.resolve(".local/toolchains").toRealPath();
        var storage = new Storage(work, work, tools.resolve("downloads"), work, work, work);
        var toolchain = toolchain(root, tools, storage);
        var manifest = toolchain.manifest;
        Path platform = toolchain.platform();
        var producer =
                new Artifacts(
                        profile,
                        storage,
                        toolchain,
                        recipe,
                        work,
                        logical -> {
                            throw new AssertionError("Unexpected Android input: " + logical);
                        },
                        ignored -> {});
        var nativePin =
                Json.obj(
                        Json.obj(manifest, "androidNativeComponents"),
                        profile.id() + "/qg-runtime-arm64");
        String hash = Json.str(nativePin, "sha256");
        Path runtime = tools.resolve("android-native").resolve(hash).resolve("libqg_runtime.so");

        if (!FilesSupport.hash(runtime).equals(hash)) {
            throw new AssertionError("Wrong ARM64 runtime");
        }

        producer.useNativeComponent("component:qg-runtime-arm64", runtime);
        producer.useOriginal("QGAPI", originals);
        checkQgapiConsumer(originals, producer.resolve("patched:QGAPI"), profile, work, platform);

        // Navi is now installed unmodified. Keep the original pin, not a fictitious signed output.
        var pins = originalPins(externalVehicle(profile));

        if (profile.originalNavi()) {
            checkOriginalPin(
                    "Navi",
                    Json.obj(Json.obj(profile.data(), "original"), "Navi"),
                    originals.resolve("Navi.apk"),
                    pins);
        }

        Path gallery = producer.resolve("component:gallery-arm64-libraries");
        var libraries = GalleryArm64Libraries.selected(gallery.getParent().resolve("source"));

        for (String name : new TreeSet<>(pins.keySet())) {
            if (name.equals("Navi")) {
                continue;
            }

            producer.useOriginal(name, originals);
            Path output = producer.resolve("patched:" + name);
            var result =
                    verifyPatchedApk(
                            name,
                            originals,
                            output,
                            profile,
                            work,
                            platform,
                            isUsbMedia(name) ? libraries : Map.of());
            System.out.println(profile.id() + " " + name + " " + Json.write(result));
        }
    }

    private static boolean isUsbMedia(String name) {
        return name.equals("Gallery") || name.equals("Video");
    }

    private static Map<String, String> originalPins(boolean vehicle) {
        return Map.ofEntries(
                Map.entry(
                        "UserCenter",
                        vehicle
                                ? "c1fcb3630db784492188a51abc1e4f28e93a1d5cd52b623d9ab687b5887f9c39"
                                : "004ddb9d8c97e024174808502bdcd1ba262166886ab00210ecde911d6254f0d5"),
                Map.entry(
                        "Gallery",
                        vehicle
                                ? "c30633d39bb4127ac7fcd79300f00f2be608ff6b59cb24ebf855471e967be537"
                                : "f716384510601971d1dc80a45304aac09e03530e5073c1497255b2cb810aae30"),
                Map.entry(
                        "Video",
                        vehicle
                                ? "11a3bd57f07d7d4757a904ee49eb7124663ea73d841e5c51e39f1207fc56feee"
                                : "ecc612fe82a008a91382ccdf993cd72c44840e186d0a00af9f0dbf9f2fbf2ae3"),
                Map.entry(
                        "AudioPolicy",
                        vehicle
                                ? "2152a99acdbee41626c6b661fe6509dd2c9487d3cad6a66aad6320bbb00cc039"
                                : "83fe6f4fd7a02135fb84e02ef8298cefa42365e970f0760a3b90a60de9582aac"),
                Map.entry(
                        "Launcher",
                        vehicle
                                ? "b3287150827e7fa51072bcbcba257539101cda8433c5f9d3a95f4ca905abd567"
                                : "48665cf9d6bb50b49b3aa0b1aa73bdb0ac5d9d7071240c46c7f13d07d4114d7e"),
                Map.entry(
                        "MusicConcate",
                        vehicle
                                ? "3dfa09d39638888de1f79d679867d1ac57c9a165a0eed6d43b39aedc4be1ea33"
                                : "5c4d5470b552c69575d5ea285220249ef2ec54ba79160bc6d004199232b0c389"),
                Map.entry(
                        "Setting",
                        vehicle
                                ? "6f96bbeb58bf915b0a2d60817082cdca3523e3a2d00c144544cb92b4e5be6870"
                                : "6a902c0458c68b66317fa666f7ee783d38d028392a3c114d1ae3675bdedc2c03"),
                Map.entry(
                        "SystemUI",
                        vehicle
                                ? "b676a3a426ba3b59fabb9d98355ff0e0ac7b07d7ad6545ac44d9cbf85f1700c1"
                                : "0d5e7a4c4556c19aa417cef3ded9bc0824f58e36346109e75ce0197643ce05fd"),
                Map.entry(
                        "SystemService",
                        vehicle
                                ? "3b38818c46903a3786df70793712c2d2d043cfb516279b49fa412acf4a1e9c9c"
                                : "a53b1d5e52f25d0bb5fb8e84b743f59ef05114b861b8f30f1ada1cbd86215e7b"),
                Map.entry(
                        "QGSettingProvider",
                        vehicle
                                ? "972c40dc151a9bc64ab29296176a8575d2521fed78e35c41b64ff5a6bf34c3f1"
                                : "aa50fb67ef3d63038a5a0001edea8d9d46c4342b5905129b036040670f25ae72"),
                Map.entry(
                        "KeyManagerService",
                        vehicle
                                ? "951abb4f86540663fd654138b7e58cd0226d5dfa0470a4f5e85384bcdedbb78e"
                                : "511eaafefe567e5c08f5683ba86aab043dffbfc21efab9e00cdf4cd8caf67505"),
                Map.entry(
                        "Hiboard",
                        vehicle
                                ? "902562587355d9e48d3878773da7955cd5a793c03e5ba6e5b595a317c7ec0f39"
                                : "648c91cccacae25b6810f93b44bfa2b7aed71cadee44353a964d09658cb8f858"),
                Map.entry(
                        "VehicleAir",
                        vehicle
                                ? "b7b80ed1ff6b7b054d6035c6e39e7c04d97e9f2d906cd42f82f9da3a61e2fa2b"
                                : "f23357cc0199331ab3ffde0d4e209486698ae9d6c858827b1815cb9c0419aa82"),
                Map.entry(
                        "VehicleSetting",
                        vehicle
                                ? "f37a53f1397678af472a87d89d903ba8f6ed6ac892d83ae3117b57bbe3b21360"
                                : "cd5f85c02e10b4ed99691251caf73b137fb7a152186fad3057578f1c0317dd92"),
                Map.entry(
                        "QGMedia",
                        vehicle
                                ? "533a0b0dc5ccbe91a42847fac20c5735bd8d78a28bbb980a6bf365dd5ed0fba0"
                                : "c6f96ac40525aac9600731f7494cc3d23cb969c4a88ff2815526abe7da2e6d2e"),
                Map.entry(
                        "Navi",
                        vehicle
                                ? "dceddff70db38bacb50ebffa46d36da76f70e5596c6184bca51c48c3ed562a05"
                                : "966e2275de7faff2012ec3a2b01b6833f177c58460c1d052305853d97da7f73b"),
                Map.entry(
                        "Camera",
                        vehicle
                                ? "c680a80c0bfb13911979693c7dc46e8f75df69b361fc6f17a3a94aef28fbaabf"
                                : "17e34bdc4d4bdfd8a42cc99feb3bc7165f0c1ad90bc131127b1618e45b672507"));
    }

    private static Map<String, List<String>> expectedSteps(boolean vehicle, boolean usb) {
        String framework = vehicle ? "framework-libraries" : "api30-framework-libraries";
        var steps = new TreeMap<String, List<String>>();

        steps.put("AudioPolicy", List.of("api30-audio-policy"));
        steps.put(
                "Launcher",
                vehicle
                        ? List.of(
                                framework,
                                "api30-launcher-power",
                                "api30-aqy-provider",
                                "api30-launcher-canbus",
                                "api30-launcher-dvr",
                                "api30-widget-bt-music",
                                "api30-navigation-owner")
                        : List.of(
                                "api30-launcher-power",
                                "api30-aqy-provider",
                                "api30-launcher-dvr",
                                "api30-launcher-canbus",
                                "api30-widget-bt-music",
                                "api30-navigation-owner"));
        steps.put(
                "MusicConcate",
                vehicle
                        ? List.of(
                                framework,
                                "music-optional-arm32",
                                "api30-music-page",
                                "api30-music-fullscreen")
                        : List.of(
                                "music-optional-arm32",
                                "api30-music-page",
                                "api30-music-fullscreen"));
        steps.put(
                "Setting",
                vehicle
                        ? List.of(framework, "api30-str-power", "api30-settings-voice-clone")
                        : List.of(
                                "api30-str-power",
                                "api30-settings-voice-clone",
                                "api30-settings-voice-mute"));
        steps.put("SystemUI", List.of(framework, "api30-systemui-routing"));
        steps.put("SystemService", List.of(framework, "api30-network"));
        steps.put("QGSettingProvider", List.of(framework));
        steps.put("KeyManagerService", List.of("api30-keymanager", "api30-key-ingress"));
        steps.put(
                "Hiboard",
                vehicle
                        ? List.of(
                                "api30-hiboard-libraries",
                                "api30-hiboard-routing",
                                "api30-hiboard-startup")
                        : List.of("api30-hiboard-routing", "api30-hiboard-startup"));
        steps.put(
                "VehicleAir",
                vehicle
                        ? List.of("api30-vehicle-libraries", "api30-vehicle-air-translated-runtime")
                        : List.of("api30-vehicle-air-translated-runtime"));
        steps.put("VehicleSetting", vehicle ? List.of("api30-vehicle-libraries") : List.of());
        addMediaSteps(steps, framework, vehicle, usb);

        return steps;
    }

    private static void addMediaSteps(
            Map<String, List<String>> steps, String framework, boolean vehicle, boolean usb) {
        String cloud = "api30-media-cloud-availability", runtime = "api30-media-runtime";

        steps.put(
                "QGMedia",
                List.of(
                        vehicle ? runtime : cloud,
                        vehicle ? cloud : runtime,
                        "api30-media-notification-actions",
                        "api30-usb-player"));
        steps.put(
                "Camera",
                List.of(
                        vehicle ? "api30-navigation-camera-libraries" : "api30-camera-libraries",
                        "api30-camera-virtual"));
        steps.put("BluetoothPhone", List.of("api30-phone-provider"));
        steps.put("ThirdScreen", List.of(framework, "api30-thirdscreen-rear"));
        steps.put(
                "Gallery",
                usb
                        ? List.of("api30-gallery-arm64", "usb-gallery-port-metadata")
                        : List.of("api30-gallery-arm64"));
        steps.put(
                "Video",
                usb
                        ? List.of(
                                "api30-gallery-arm64",
                                "usb-video-port-metadata",
                                "api30-video-translated-runtime")
                        : List.of("api30-gallery-arm64", "api30-video-translated-runtime"));
        steps.put(
                "Dvr",
                List.of(
                        "api30-dvr-arm64",
                        "api30-framework-libraries",
                        "api30-dvr-camera-virtual"));
        steps.put("Ivoka", List.of(framework, "api30-ivoka-boot"));
        steps.put("SystemPolicy", List.of("api30-systempolicy-hardware"));
        steps.put("QGBus", List.of("api30-qgbus-libraries"));
        steps.put("api30-stock-statusbar", List.of("api30-stock-statusbar"));

        steps.put("UserCenter", List.of("api30-login-str-power"));

        for (String name : List.of("WecarFlow", "HiCar", "Bill")) {
            steps.put(name, List.of());
        }

        if (vehicle) {
            steps.put("CloudApp", List.of());
        }
    }

    private static Map<String, Object> expectedPatch(String name, List<String> steps) {
        var patch = new TreeMap<String, Object>();

        patch.put("type", "apk");
        patch.put("input", "original:" + name);
        patch.put("steps", steps.stream().map(step -> step + ".json").toList());

        switch (name) {
            case "api30-stock-statusbar" ->
                    patch.put("input", "android:/system_ext/priv-app/SystemUI/SystemUI.apk");
            case "BluetoothPhone" -> patch.put("sign", "platform");
            case "VehicleAir" -> patch.put("uses", List.of("component:qg-runtime-arm64"));
            case "Gallery" -> patch.put("uses", List.of("component:gallery-arm64-libraries"));
            case "Video" ->
                    patch.put(
                            "uses",
                            List.of(
                                    "component:gallery-arm64-libraries",
                                    "component:qg-runtime-arm64"));
            case "Dvr" -> patch.put("uses", List.of("component:dvr-arm64-libraries"));
            default -> {}
        }

        return patch;
    }

    private static Map<String, String> privApp(
            String name, String directory, String pkg, boolean mode) {
        var entry =
                new TreeMap<>(
                        Map.of(
                                "artifact",
                                "patched:" + name,
                                "type",
                                "apk",
                                "target",
                                "/system/priv-app/" + directory + "/" + directory + ".apk",
                                "package",
                                pkg));

        if (mode) {
            entry.put("mode", "0644");
        }

        return entry;
    }

    private static Map<String, String> expectedInstall(String name, boolean vehicle) {
        var simple = Map.of("artifact", "patched:" + name, "type", "apk");

        return switch (name) {
            case "Setting" ->
                    privApp(name, "Setting-release-signed", "com.qinggan.app.setting", true);
            case "AudioPolicy" ->
                    privApp(name, "AudioPolicy-release", "com.qinggan.audiopolicy.service", false);
            case "Launcher" ->
                    privApp(name, "Launcher-release-signed", "com.qinggan.app.launcher", false);
            case "KeyManagerService" ->
                    privApp(
                            name,
                            "KeyManagerService-release",
                            "com.qinggan.keymanager.service",
                            false);
            case "Hiboard" ->
                    privApp(name, "Hiboard-release-signed", "com.qinggan.app.hiboard", false);
            case "QGMedia" -> privApp(name, "qgmedia-release-signed", "com.qinggan.media", false);
            case "QGSettingProvider" ->
                    vehicle
                            ? simple
                            : privApp(
                                    name,
                                    "QGSettingProvider-release",
                                    "com.qinggan.providers.settings",
                                    true);
            case "VehicleAir" ->
                    vehicle
                            ? simple
                            : privApp(
                                    name,
                                    "VehicleAir-release-signed",
                                    "com.qinggan.app.vehicle",
                                    true);
            case "VehicleSetting" ->
                    vehicle
                            ? simple
                            : privApp(
                                    name,
                                    "VehicleSetting-release-signed",
                                    "com.qinggan.app.vehiclesetting",
                                    true);
            case "BluetoothPhone" ->
                    privApp(
                            name,
                            "BluetoothPhone-release-signed",
                            "com.qinggan.bluetoothphone",
                            true);
            case "ThirdScreen" ->
                    privApp(
                            name,
                            "ThirdScreen-release-signed",
                            "com.qinggan.app.thirdscreen",
                            false);
            case "QGBus" -> privApp(name, "QGBus-release", "com.qinggan.QGBus", false);
            case "SystemPolicy" ->
                    privApp(name, "SystemPolicy-release", "com.qinggan.systempolicy", false);
            case "api30-stock-statusbar" ->
                    Map.of(
                            "artifact",
                            "patched:" + name,
                            "type",
                            "file",
                            "target",
                            "/system/system_ext/priv-app/SystemUI/SystemUI.apk",
                            "mode",
                            "0644");
            default -> simple;
        };
    }

    private static void checkInstallGraph(ProfileRegistry.Profile profile) {
        boolean vehicle = externalVehicle(profile);
        var steps = expectedSteps(vehicle, usbVisibility(profile));

        checkQgapiGraph(profile);
        checkDeclaredPatches(profile, steps);
        checkInstalledPatches(profile, steps.keySet());
    }

    private static void checkGraphMutations(ProfileRegistry.Profile profile) {
        for (boolean omit : List.of(true, false)) {
            for (var step :
                    List.of(
                            Map.entry("Ivoka", "api30-ivoka-boot.json"),
                            Map.entry("UserCenter", "api30-login-str-power.json"),
                            Map.entry("Gallery", "usb-gallery-port-metadata.json"),
                            Map.entry("Video", "usb-video-port-metadata.json"),
                            Map.entry("QGAPI", "original-navi-vin.json"),
                            Map.entry("QGAPI", "usb-port-metadata.json"),
                            Map.entry("Launcher", "api30-widget-bt-music.json"),
                            Map.entry("Launcher", "api30-navigation-owner.json"))) {
                var patches = Json.obj(profile.data(), "patches");
                var patch = Json.obj(patches, step.getKey());
                var steps = Json.list(patch.get("steps"));
                int index = steps.indexOf(step.getValue());

                if (omit) {
                    steps.remove(index);
                } else if (steps.size() == 1) {
                    steps.add(step.getValue());
                } else {
                    steps.set(index, steps.getFirst());
                }

                patch.put("steps", steps);
                patches.put(step.getKey(), patch);
                rejectGraph(profile, "patches", patches, step.getValue());
            }

            var installs = Json.list(profile.data().get("install"));
            var navi =
                    installs.stream()
                            .map(Json::object)
                            .filter(e -> "original:Navi".equals(e.get("artifact")))
                            .findFirst()
                            .orElseThrow();
            installs.remove(navi);

            if (!omit) {
                navi.put("artifact", "original:Gallery");
                installs.add(navi);
            }

            rejectGraph(profile, "install", installs, "Navi");
        }
    }

    private static void rejectGraph(
            ProfileRegistry.Profile profile, String key, Object value, String label) {
        var data = new TreeMap<>(profile.data());

        data.put(key, value);
        var changed =
                new ProfileRegistry.Profile(
                        profile.id(),
                        profile.revision(),
                        data,
                        profile.resourcePrefix(),
                        profile.sourceRoot());

        try {
            checkInstallGraph(changed);
        } catch (AssertionError expected) {
            return;
        }

        throw new AssertionError("Accepted altered graph: " + label);
    }

    private static void checkDeclaredPatches(
            ProfileRegistry.Profile profile, Map<String, List<String>> steps) {
        var declared = new TreeSet<String>();

        for (var patch : Json.obj(profile.data(), "patches").entrySet()) {
            if (!"apk".equals(Json.object(patch.getValue()).get("type"))) {
                continue;
            }

            String name = patch.getKey();

            if (!steps.containsKey(name)
                    || !expectedPatch(name, steps.get(name)).equals(patch.getValue())) {
                throw new AssertionError("Unknown or changed APK patch chain: " + name);
            }

            declared.add(name);
        }

        if (!declared.equals(steps.keySet())) {
            throw new AssertionError("Missing APK declarations");
        }
    }

    private static void checkInstalledPatches(ProfileRegistry.Profile profile, Set<String> names) {
        var installed = new TreeSet<String>();
        int originalNavi = 0;

        for (Object value : Json.list(profile.data().get("install"))) {
            var entry = Json.object(value);
            String ref = Json.str(entry, "artifact");

            if (ref.endsWith(":Navi")
                    || "com.baidu.naviauto".equals(entry.get("package"))
                    || "/system/priv-app/dueros/Dueros-h97c-signed.apk"
                            .equals(entry.get("target"))) {
                if (!entry.equals(
                        Map.of(
                                "artifact",
                                "original:Navi",
                                "type",
                                "apk",
                                "target",
                                "/system/priv-app/dueros/Dueros-h97c-signed.apk",
                                "package",
                                "com.baidu.naviauto"))) {
                    throw new AssertionError("Unexpected stock Navi installation");
                }

                originalNavi++;
            }

            if (!ref.startsWith("patched:")) {
                if (ref.startsWith("original:") && names.contains(ref.substring(9))) {
                    throw new AssertionError("Unpatched duplicate: " + ref);
                }

                continue;
            }

            String name = ref.substring(8);

            if (!names.contains(name) && !"apk".equals(entry.get("type"))) {
                continue;
            }

            if (!expectedInstall(name, externalVehicle(profile)).equals(entry)
                    || !installed.add(name)) {
                throw new AssertionError("Wrong or duplicate patched APK installation: " + name);
            }
        }

        if (originalNavi != (profile.originalNavi() ? 1 : 0) || !installed.equals(names)) {
            throw new AssertionError(
                    "Expected exact patched APK declaration and installation graph");
        }
    }

    private static Map<String, Object> verifyPatchedApk(
            String name,
            Path originals,
            Path output,
            ProfileRegistry.Profile profile,
            Path work,
            Path platform,
            Map<String, byte[]> libraries)
            throws Exception {
        var spec = Json.obj(Json.obj(profile.data(), "original"), name);
        Path input = originals.resolve(Json.str(spec, "file"));

        checkOriginalPin(name, spec, input, originalPins(externalVehicle(profile)));
        checkSignature(name, output);
        var before = new TreeMap<>(NativeCore.entries(input));
        var after = new TreeMap<>(NativeCore.entries(output));

        for (var library : libraries.entrySet()) {
            String path = library.getKey();

            if (before.containsKey(path)
                    || !Arrays.equals(library.getValue(), after.remove(path))) {
                throw new AssertionError("Wrong ARM64 library: " + name + "/" + path);
            }
        }

        Set<String> removed = removedNatives(name);

        for (String entry : removed) {
            if (!before.containsKey(entry) || after.containsKey(entry)) {
                throw new AssertionError(
                        "Exact optional native removal failed: " + name + "/" + entry);
            }
        }

        checkSignedCode(name, profile, input, before, after);

        var helpers = helperSources(name, profile);
        checkHelpers(name, before, after, helpers, work, platform);
        var expectedNames = new TreeSet<>(before.keySet());
        expectedNames.removeIf(DexOperations::signatureEntry);
        expectedNames.removeAll(removed);
        expectedNames.addAll(helpers.keySet());
        var actualNames = new TreeSet<>(after.keySet());
        actualNames.removeIf(DexOperations::signatureEntry);

        if (!expectedNames.equals(actualNames)) {
            throw new AssertionError("Unapproved APK entry inventory change: " + name);
        }

        int preserved = 0;
        long bytes = 0;

        for (String entry : expectedNames) {
            if (helpers.containsKey(entry)) {
                continue;
            }

            byte[] expected = rewrittenEntry(name, entry, profile, input, before.get(entry));

            if (expected == null) {
                expected = before.get(entry);
                preserved++;
                bytes += expected.length;
            }

            if (!Arrays.equals(expected, after.get(entry))) {
                throw new AssertionError("Unapproved content change: " + name + "/" + entry);
            }
        }

        if (!FilesSupport.hash(input).equals(Json.str(spec, "sha256"))) {
            throw new AssertionError("Original modified during verification");
        }

        return Map.of(
                "unchanged_entries",
                preserved,
                "unchanged_content_bytes",
                bytes,
                "removed_optional_native_entries",
                removed.size(),
                "signature_verified",
                true,
                "output_sha256",
                FilesSupport.hash(output));
    }

    private static Map<String, Path> helperSources(String name, ProfileRegistry.Profile profile)
            throws Exception {
        if (usbVisibility(profile) && isUsbMedia(name)) {
            return Map.of(
                    name.equals("Gallery") ? "classes3.dex" : "classes7.dex",
                    source(profile, "usb-port-metadata/src"));
        }

        return switch (name) {
            case "AudioPolicy" -> Map.of("classes2.dex", AudioPolicyGuard.helperSource());
            case "SystemUI" -> Map.of("classes2.dex", source(profile, "systemui-routing/src"));
            case "Hiboard" -> Map.of("classes3.dex", source(profile, "api30-hiboard-routing/src"));
            case "Camera" ->
                    Map.of("classes3.dex", source(profile, CameraVirtualGuard.HELPER_ROOT));
            case "Launcher" ->
                    Map.of(
                            "classes4.dex",
                            source(profile, LauncherDvrGuard.HELPER_ROOT),
                            "classes5.dex",
                            profile.sourceRoot()
                                    .resolve(
                                            "profiles/common-qinggan-11/patches/api30-navigation-owner/src"));
            case "QGMedia" -> Map.of("classes5.dex", source(profile, "api30-usb-player/src"));
            default -> Map.<String, Path>of();
        };
    }

    private static Path source(ProfileRegistry.Profile profile, String relative) throws Exception {
        return Storage.confined(
                profile.sourceRoot().resolve("profiles").resolve(profile.id()).resolve("patches"),
                relative);
    }

    private static void checkHelpers(
            String name,
            Map<String, byte[]> before,
            Map<String, byte[]> after,
            Map<String, Path> helpers,
            Path work,
            Path platform)
            throws Exception {
        for (var helper : helpers.entrySet()) {
            String slot = helper.getKey();
            Path dex =
                    GuestJava.compile(
                            new GuestJava.Unit(helper.getValue(), 30),
                            platform,
                            work.resolve("verify-" + name + "-" + slot));

            if (before.containsKey(slot)
                    || !FilesSupport.tree(dex).keySet().equals(Set.of("classes.dex"))
                    || !Arrays.equals(
                            Files.readAllBytes(dex.resolve("classes.dex")), after.get(slot))) {
                throw new AssertionError(
                        "Exact, collision-free helper required: " + name + "/" + slot);
            }
        }
    }

    private static void checkSignedFft(
            ProfileRegistry.Profile profile, Path input, byte[] original, byte[] signed)
            throws Exception {
        var ordinary = new TreeMap<>(constants(profile, "api30-audio-policy"));

        if (!Boolean.TRUE.equals(ordinary.remove("fft_without_vendor_sessions"))) {
            throw new AssertionError("Missing FFT guard");
        }

        var actual = AudioPolicyGuard.classes(signed);
        AudioPolicyGuardTest.checkFft(actual);
        AudioPolicyGuardTest.checkPreservedOwners(AudioPolicyGuard.classes(original), actual);
        var baseline =
                AudioPolicyGuard.classes(
                        AudioPolicyGuard.apply(ordinary, 30, "arm64-v8a", input, original));

        if (!actual.keySet().equals(baseline.keySet())) {
            throw new AssertionError("FFT guard changed the class inventory");
        }

        var changed = new TreeSet<String>();

        for (var type : actual.values()) {
            var previous = baseline.get(type.getType());

            if (FrameworkDexMaterializer.semantic(previous)
                    .equals(FrameworkDexMaterializer.semantic(type))) {
                continue;
            }

            var methods = new TreeMap<String, org.jf.dexlib2.iface.Method>();

            for (var method : previous.getMethods()) {
                methods.put(method.toString(), method);
            }

            for (var method : type.getMethods()) {
                var old = methods.remove(method.toString());

                if (old == null) {
                    throw new AssertionError("Unexpected added method: " + method);
                }

                if (!FrameworkDexMaterializer.semantic(old)
                        .equals(FrameworkDexMaterializer.semantic(method))) {
                    changed.add(method.toString());
                }
            }

            if (!methods.isEmpty()) {
                throw new AssertionError("Removed methods: " + methods.keySet());
            }
        }

        String prefix = "Lcom/qinggan/audiopolicy/service/fft/";

        if (!changed.equals(
                Set.of(
                        prefix + "FFTService;->onCreate()V",
                        prefix + "FFTService;->onDestroy()V",
                        prefix + "SoundFFT3;->b()V"))) {
            throw new AssertionError("Unexpected signed FFT delta: " + changed);
        }
    }

    private static void checkOriginalPin(
            String name, Map<String, Object> spec, Path input, Map<String, String> originalPins)
            throws Exception {
        if (!Json.str(spec, "file")
                        .equals(
                                name.equals("AudioPolicy")
                                        ? "AudioPolicy-release.apk"
                                        : name + ".apk")
                || !originalPins.get(name).equals(Json.str(spec, "sha256"))
                || !FilesSupport.hash(input).equals(originalPins.get(name))) {
            throw new AssertionError("Original pin changed: " + name);
        }
    }

    private static Set<String> removedNatives(String name) {
        Set<String> removed =
                name.equals("AudioPolicy")
                        ? Set.of("lib/armeabi/libqg_audio_jni.so")
                        : name.equals("QGMedia")
                                ? Set.of(
                                        "lib/armeabi-v7a/lib2496p2p.so",
                                        "lib/armeabi-v7a/libQPlayer.so",
                                        "lib/armeabi-v7a/libSuperSound3.so",
                                        "lib/armeabi-v7a/libcrypto_1_1.so",
                                        "lib/armeabi-v7a/libdeStream.so",
                                        "lib/armeabi-v7a/libkaolafmffmpeg.so",
                                        "lib/armeabi-v7a/libkaolafmplayer.so",
                                        "lib/armeabi-v7a/libkaolafmsdl.so",
                                        "lib/armeabi-v7a/libkaolafmse.so",
                                        "lib/armeabi-v7a/libkaolafmsoundtouch.so",
                                        "lib/armeabi-v7a/libkpk.so",
                                        "lib/armeabi-v7a/libkwbase.so",
                                        "lib/armeabi-v7a/libkwffmpeg.so",
                                        "lib/armeabi-v7a/libkwffutil.so",
                                        "lib/armeabi-v7a/libkwinfodecode.so",
                                        "lib/armeabi-v7a/libkwplayer.so",
                                        "lib/armeabi-v7a/libkwsdl.so",
                                        "lib/armeabi-v7a/libmusic3d.so",
                                        "lib/armeabi-v7a/libopenal.so",
                                        "lib/armeabi-v7a/libopenalwrapper.so",
                                        "lib/armeabi-v7a/libp2p.so",
                                        "lib/armeabi-v7a/libqcOpenSSL.so",
                                        "lib/armeabi-v7a/libssl_1_1.so",
                                        "lib/armeabi-v7a/libtmefriendship.so")
                                : name.equals("MusicConcate")
                                        ? Set.of(
                                                "lib/armeabi-v7a/libBugly.so",
                                                "lib/armeabi-v7a/libpl_droidsonroids_gif.so")
                                        : Set.of();

        return removed;
    }

    private static void checkAudioPolicyHelper(
            Map<String, byte[]> before, Map<String, byte[]> after) throws Exception {
        if (!NativeCore.hash(before.get("lib/armeabi/libqg_audio_jni.so"))
                        .equals("bae1f5b9867ac1ec8d9ea8f64f61bfca7bbdc5ecb28d4e14cfadeeb1ad32d27b")
                || before.containsKey("classes2.dex")
                || !after.containsKey("classes2.dex")) {
            throw new AssertionError(
                    "Exact provider JNI removal and collision-free helper DEX required");
        }

        var helper = AudioPolicyGuard.classes(after.get("classes2.dex"));

        if (helper.size() != 16
                || !helper.containsKey("Lcom/voyemu/oem/audio/OemAudioPolicy$PolicySnapshot;")
                || !helper.containsKey("Lcom/voyemu/oem/audio/OemAudioPolicy$FocusStep;")
                || !helper.containsKey(AudioPolicyGuard.HELPER)
                || !helper.containsKey("Lcom/voyemu/oem/audio/OemAudioPolicyUnavailable;")
                || !Collections.disjoint(
                        helper.keySet(),
                        AudioPolicyGuard.classes(before.get("classes.dex")).keySet())) {
            throw new AssertionError("Exact sixteen helper classes must not shadow OEM classes");
        }

        for (String type : helper.keySet()) {
            if (!type.equals("Lcom/voyemu/oem/audio/OemAudioPolicyUnavailable;")
                    && !type.equals(AudioPolicyGuard.HELPER)
                    && !type.startsWith("Lcom/voyemu/oem/audio/OemAudioPolicy$")) {
                throw new AssertionError("Foreign helper class: " + type);
            }
        }
    }

    static void checkSignature(String name, Path output) throws Exception {
        var signature =
                new ApkVerifier.Builder(output.toFile())
                        .setMinCheckedPlatformVersion(30)
                        .build()
                        .verify();

        if (!signature.isVerified()
                || signature.getSignerCertificates().size() != 1
                || !NativeCore.hash(signature.getSignerCertificates().get(0).getEncoded())
                        .equals(
                                "c8a2e9bccf597c2fb6dc66bee293fc13f2fc47ec77bc6b2b0d52c11f51192ab8")) {
            throw new AssertionError("Prepared APK signature/base certificate differs: " + name);
        }
    }

    private static void checkSignedCode(
            String name,
            ProfileRegistry.Profile profile,
            Path input,
            Map<String, byte[]> before,
            Map<String, byte[]> after)
            throws Exception {
        if (name.equals("AudioPolicy")) {
            checkAudioPolicyHelper(before, after);
            checkSignedFft(profile, input, before.get("classes.dex"), after.get("classes.dex"));
        }

        if (name.equals("Launcher")) {
            SignedWidgetTest.check(before.get("classes2.dex"), after.get("classes2.dex"));
            SignedNavigationTest.verify(before.get("classes2.dex"), after.get("classes2.dex"));
        }

        if (name.equals("UserCenter")) {
            SignedLoginStrTest.verify(after.get("classes11.dex"));
        }
    }

    private static byte[] rewrittenEntry(
            String name, String entry, ProfileRegistry.Profile profile, Path input, byte[] expected)
            throws Exception {
        if (name.equals("UserCenter")) {
            return entry.equals("classes11.dex") ? SignedLoginStrTest.expected(expected) : null;
        }

        return rewrittenFrameworkEntry(name, entry, profile, input, expected);
    }

    private static byte[] rewrittenFrameworkEntry(
            String name, String entry, ProfileRegistry.Profile profile, Path input, byte[] expected)
            throws Exception {
        if (name.equals("SystemUI") && entry.equals("classes.dex")) {
            return SystemUiRouting.apply(
                    Json.obj(
                            Json.object(
                                    ProfileRegistry.patchMetadata(profile)
                                            .get("api30-systemui-routing.json")),
                            "constants"),
                    30,
                    input,
                    expected);
        }

        if (name.equals("AudioPolicy") && entry.equals("classes.dex")) {
            return AudioPolicyGuard.apply(
                    constants(profile, "api30-audio-policy"), 30, "arm64-v8a", input, expected);
        }

        if (entry.equals("AndroidManifest.xml") && !isUsbMedia(name)) {
            boolean vehicle = externalVehicle(profile);
            List<String> libraries;

            if (name.equals("AudioPolicy")) {
                libraries = List.of("QGAPI");
            } else if (name.equals("KeyManagerService")) {
                libraries =
                        vehicle
                                ? List.of("QGAPI", "QGMOD", "QGVehicle", "VoyemuFreeWheel")
                                : List.of("QGAPI", "QGMOD", "VoyemuFreeWheel");
            } else if (vehicle) {
                libraries = List.of("QGAPI", "QGMOD", "QGVehicle");
            } else if (name.equals("QGMedia")) {
                libraries = List.of("QGAPI", "QGMOD");
                expected =
                        MediaCloudManifestGuard.apply(
                                constants(profile, MediaCloudConfigGuard.NAME),
                                30,
                                "arm64-v8a",
                                input,
                                expected);
            } else if (Set.of("SystemUI", "SystemService", "QGSettingProvider", "Camera")
                    .contains(name)) {
                libraries = List.of("QGAPI");
            } else {
                return null;
            }

            expected = ManifestLibraries.add(expected, libraries);

            return name.equals("QGMedia") && vehicle
                    ? MediaCloudManifestGuard.apply(
                            constants(profile, MediaCloudConfigGuard.NAME),
                            30,
                            "arm64-v8a",
                            input,
                            expected)
                    : expected;
        }

        if (name.equals("Camera") && entry.equals("classes.dex")) {
            return CameraVirtualGuard.apply(
                    constants(profile, CameraVirtualGuard.NAME), 30, "arm64-v8a", input, expected);
        }

        return rewrittenGuardEntry(name, entry, profile, input, expected);
    }

    private static byte[] rewrittenGuardEntry(
            String name, String entry, ProfileRegistry.Profile profile, Path input, byte[] expected)
            throws Exception {
        if (usbVisibility(profile)) {
            if (name.equals("Gallery") && entry.equals("classes2.dex")) {
                return Free731UsbGuard.apply(expected, Free731UsbGuard.Layout.GALLERY);
            }

            if (name.equals("Video") && entry.equals("classes.dex")) {
                return Free731UsbGuard.apply(expected, Free731UsbGuard.Layout.VIDEO);
            }
        }

        if (name.equals("Launcher")
                && (entry.equals("classes.dex") || entry.equals("classes2.dex"))) {
            expected =
                    LauncherPowerGuard.apply(
                            constants(profile, LauncherPowerGuard.NAME),
                            30,
                            input,
                            expected,
                            entry);

            if (entry.equals("classes2.dex")) {
                expected =
                        AqyProviderGuard.apply(
                                constants(profile, AqyProviderGuard.NAME), 30, input, expected);
                var dvr = constants(profile, LauncherDvrGuard.NAME);
                var canbus = constants(profile, LauncherCanbusGuard.NAME);

                if (externalVehicle(profile)) {
                    expected = LauncherCanbusGuard.apply(canbus, 30, "arm64-v8a", input, expected);
                    expected = LauncherDvrGuard.apply(dvr, 30, "arm64-v8a", input, expected);
                } else {
                    expected = LauncherDvrGuard.apply(dvr, 30, "arm64-v8a", input, expected);
                    expected = LauncherCanbusGuard.apply(canbus, 30, "arm64-v8a", input, expected);
                }

                expected =
                        WidgetBtMusicGuard.apply(
                                constants(profile, WidgetBtMusicGuard.NAME),
                                30,
                                "arm64-v8a",
                                input,
                                expected);

                return NavigationOwnerGuard.apply(input, expected);
            }

            return expected;
        }

        return rewrittenAppEntry(name, entry, profile, input, expected);
    }

    private static byte[] rewrittenAppEntry(
            String name, String entry, ProfileRegistry.Profile profile, Path input, byte[] expected)
            throws Exception {
        if (name.equals("KeyManagerService") && entry.equals("classes.dex")) {
            expected =
                    KeyManagerGuard.apply(
                            constants(profile, KeyManagerGuard.NAME), 30, input, expected);
            expected =
                    KeyManagerIngressGuard.apply(
                            constants(profile, KeyManagerIngressGuard.NAME), 30, input, expected);

            return expected;
        }

        if (name.equals("Hiboard") && entry.equals("classes.dex")) {
            var constants =
                    Json.obj(
                            Json.object(
                                    ProfileRegistry.patchMetadata(profile)
                                            .get("api30-hiboard-startup.json")),
                            "constants");

            return HiboardStartupGuard.apply(
                    constants,
                    30,
                    input,
                    HiboardRouting.apply(
                            constants(profile, HiboardRouting.NAME), 30, input, expected));
        }

        if (name.equals("QGMedia") && entry.equals("classes2.dex")) {
            return MediaNotificationGuard.apply(
                    constants(profile, MediaNotificationGuard.NAME),
                    30,
                    "arm64-v8a",
                    input,
                    expected);
        }

        return rewrittenServiceEntry(name, entry, profile, input, expected);
    }

    private static byte[] rewrittenServiceEntry(
            String name, String entry, ProfileRegistry.Profile profile, Path input, byte[] expected)
            throws Exception {
        if (name.equals("QGMedia") && entry.equals("classes3.dex")) {
            expected =
                    MediaCloudConfigGuard.apply(
                            constants(profile, MediaCloudConfigGuard.NAME),
                            30,
                            "arm64-v8a",
                            input,
                            expected);

            return UsbPlayerGuard.apply(
                    constants(profile, UsbPlayerGuard.NAME), 30, "arm64-v8a", input, expected);
        }

        if (name.equals("MusicConcate") && entry.equals("classes.dex")) {
            return MusicFullscreenGuard.apply(
                    constants(profile, MusicFullscreenGuard.NAME),
                    30,
                    input,
                    MusicPageGuard.apply(
                            constants(profile, MusicPageGuard.NAME), 30, input, expected));
        }

        if (name.equals("SystemService") && entry.equals("classes.dex")) {
            return NetworkGuard.apply(constants(profile, NetworkGuard.NAME), 30, input, expected);
        }

        if (name.equals("Setting") && entry.equals("classes.dex")) {
            expected =
                    SoundBalanceGuard.apply(
                            30,
                            SettingsVoiceCloneGuard.apply(
                                    constants(profile, SettingsVoiceCloneGuard.NAME),
                                    30,
                                    input,
                                    expected));

            return externalVehicle(profile)
                    ? expected
                    : SettingsVoiceMuteGuard.apply(
                            constants(profile, SettingsVoiceMuteGuard.NAME), 30, input, expected);
        }

        if (name.equals("Setting") && entry.equals("classes2.dex")) {
            return StrPowerGuard.apply(constants(profile, StrPowerGuard.NAME), 30, input, expected);
        }

        return null;
    }

    /** The constants of the step NAME.json that the profile declares. */
    static Map<String, Object> constants(ProfileRegistry.Profile profile, String name)
            throws Exception {
        return Json.obj(
                Json.object(ProfileRegistry.patchMetadata(profile).get(name + ".json")),
                "constants");
    }

    private static void checkQgapiGraph(ProfileRegistry.Profile profile) {
        boolean vehicle = externalVehicle(profile);
        var steps = new java.util.ArrayList<>(List.of("api30-audio-consumer.json"));

        if (profile.originalNavi()) {
            steps.add("original-navi-vin.json");

            // A profile without the QGVehicle original installs the guarded vehicle broker
            // into QGAPI itself; the external QGVehicle jar keeps its own patch instead.
            if (!vehicle) {
                steps.add("original-navi-vehicle.json");
            }
        }

        if (usbVisibility(profile)) {
            steps.add("usb-port-metadata.json");
        }

        if (!Json.obj(profile.data(), "patches")
                .get("QGAPI")
                .equals(Map.of("type", "jar", "input", "original:QGAPI", "steps", steps))) {
            throw new AssertionError("Exact QGAPI consumer chain required");
        }

        var install =
                new TreeMap<>(
                        Map.of(
                                "artifact",
                                "patched:QGAPI",
                                "type",
                                "file",
                                "target",
                                "/system/framework/QGAPI.jar"));

        if (!vehicle) {
            install.put("mode", "0644");
        }

        var installs =
                Json.list(profile.data().get("install")).stream()
                        .map(Json::object)
                        .filter(e ->
                                install.get("target").equals(e.get("target"))
                                        || "patched:QGAPI".equals(e.get("artifact"))
                                        || "original:QGAPI".equals(e.get("artifact")))
                        .toList();

        if (!installs.equals(List.of(install))) {
            throw new AssertionError("Install the genuine guarded QGAPI exactly once");
        }
    }

    private static void checkQgapiConsumer(
            Path originals, Path output, ProfileRegistry.Profile profile, Path work, Path platform)
            throws Exception {
        boolean usb = usbVisibility(profile);
        boolean vehicle = externalVehicle(profile);
        var spec = Json.obj(Json.obj(profile.data(), "original"), "QGAPI");
        Path input = originals.resolve("framework/QGAPI.jar");

        if (!Json.str(spec, "file").equals("framework/QGAPI.jar")
                || !FilesSupport.hash(input).equals(Json.str(spec, "sha256"))) {
            throw new AssertionError("Exact immutable QGAPI source required");
        }

        var before = NativeCore.entries(input);
        var after = NativeCore.entries(output);
        var inventory = new TreeSet<>(before.keySet());

        if (!inventory.equals(Set.of("classes.dex", "META-INF/MANIFEST.MF"))) {
            throw new AssertionError("Unexpected QGAPI input inventory");
        }

        inventory.remove("META-INF/MANIFEST.MF");

        if (profile.originalNavi()) {
            var helpers = qgapiHelperSources(profile, usb, vehicle);
            checkHelpers("QGAPI", before, after, helpers, work, platform);
            inventory.addAll(helpers.keySet());
        }

        if (!inventory.equals(after.keySet())) {
            throw new AssertionError("QGAPI whole ZIP inventory changed: " + after.keySet());
        }

        var expected = guardedQgapiPrimaryDex(profile, spec, input, before.get("classes.dex"), usb);

        if (!Arrays.equals(expected, after.get("classes.dex"))) {
            throw new AssertionError("Unapproved QGAPI primary DEX mutation");
        }

        if (!FilesSupport.hash(input).equals(Json.str(spec, "sha256"))) {
            throw new AssertionError("QGAPI original modified");
        }
    }

    /** Helper DEX slots of QGAPI: the VIN broker, then the vehicle broker, then the USB port. */
    private static Map<String, Path> qgapiHelperSources(
            ProfileRegistry.Profile profile, boolean usb, boolean vehicle) throws Exception {
        var helpers = new TreeMap<String, Path>();

        helpers.put(
                "classes2.dex", identitySource(profile, "api30-original-navi-identity/vin-src"));

        // A profile without the QGVehicle original installs the guarded vehicle broker
        // into QGAPI itself; the external QGVehicle jar keeps its own patch instead.
        if (vehicle) {
            return usb ? withUsbHelper(profile, helpers, "classes3.dex") : helpers;
        }

        helpers.put(
                "classes3.dex",
                identitySource(profile, "api30-original-navi-identity/vehicle-src"));

        return usb ? withUsbHelper(profile, helpers, "classes4.dex") : helpers;
    }

    private static Map<String, Path> withUsbHelper(
            ProfileRegistry.Profile profile, Map<String, Path> helpers, String slot)
            throws Exception {
        helpers.put(slot, source(profile, "usb-port-metadata/src"));

        return helpers;
    }

    private static Path identitySource(ProfileRegistry.Profile profile, String relative)
            throws Exception {
        Path shared =
                profile.sourceRoot()
                        .resolve("profiles/common-qinggan-11/patches")
                        .resolve(relative);

        return Files.isDirectory(shared) ? shared : source(profile, relative);
    }

    private static byte[] guardedQgapiPrimaryDex(
            ProfileRegistry.Profile profile,
            Map<String, Object> spec,
            Path input,
            byte[] before,
            boolean usb)
            throws Exception {
        var expected =
                AudioPolicyConsumerGuard.apply(
                        constants(profile, "api30-audio-consumer"), 30, "arm64-v8a", input, before);

        if (profile.originalNavi()) {
            expected =
                    OriginalNaviVinGuard.apply(
                            Json.str(spec, "sha256"), 30, "arm64-v8a", input, expected);

            if (!externalVehicle(profile)) {
                expected =
                        OriginalNaviVehicleGuard.apply(
                                "original:QGAPI",
                                Json.str(spec, "sha256"),
                                30,
                                "arm64-v8a",
                                input,
                                expected);
            }
        }

        return usb ? Free731UsbGuard.apply(expected, Free731UsbGuard.Layout.QGAPI) : expected;
    }
}

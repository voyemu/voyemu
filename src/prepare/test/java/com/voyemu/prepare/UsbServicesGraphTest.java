package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;

/** Resolve the actual framework graph, including both API 30 passes and helper compilation. */
public final class UsbServicesGraphTest {
    private static final String NODE = "original-navi-services";
    private static final String USB = "usb-mount-visibility.json";
    private static final String SECONDARY = "api30-secondary-navigation.json";

    private static void check(boolean ok, String message) {
        if (!ok) {
            throw new AssertionError(message);
        }
    }

    private static Path resolve(
            Path root, Path platform, String id, String abi, Path services, Path stage, String mode)
            throws Exception {
        var data = OriginalNaviFixture.resolved(root, id, abi);
        var profile =
                new ProfileRegistry.Profile(id, "", data, "voyemu/profiles/" + id + "/", root);
        var metadata = ProfileRegistry.patchMetadata(profile);
        var node = Json.obj(Json.obj(data, "patches"), NODE);
        var steps = Json.list(node.get("steps"));
        String first = (String) steps.getFirst();
        boolean secondary = Json.obj(data, "original").containsKey("QGVehicle");
        String libraries =
                secondary ? "original-navi-libraries.json" : "original-navi-sdk-libraries.json";

        check(
                steps.equals(
                        List.of("voyemu/profiles/common-qinggan-11/patches/" + libraries, USB)),
                "services order");
        check(
                node.get("input")
                        .equals(
                                secondary
                                        ? "patched:api30-secondary-navigation"
                                        : "android:/system/framework/services.jar"),
                "services source");

        switch (mode) {
            case "before" -> {
                var features = Json.obj(data, "features");
                features.remove("usb_test_volume_visibility");
                data.put("features", features);
                node.put("steps", List.of(first));
            }
            case "empty", "pin", "sdk-pin", "usb-pin" -> {
                String key =
                        switch (mode) {
                            case "sdk-pin" -> first;
                            case "usb-pin" -> USB;
                            // Both pins of a secondary profile cover its builder chain: the USB
                            // recipe and the predecessor artifact, never the libraries step.
                            default -> secondary ? SECONDARY : USB;
                        };
                var recipe = Json.obj(metadata, key);
                recipe.put(
                        "constants",
                        Map.of(
                                "original_sha256_allowlist",
                                mode.equals("empty") ? List.of() : List.of("0".repeat(64))));
                metadata.put(key, recipe);
            }
            case "missing" -> node.put("steps", List.of(USB));
            case "reverse" -> node.put("steps", List.of(USB, first));
            case "repeat" -> node.put("steps", List.of(first, USB, USB));
            case "path" -> node.put("input", "android:/system/framework/framework.jar");
            case "wrong-predecessor" -> node.put("input", "android:/system/framework/services.jar");
            case "full", "input" -> {}
            default -> throw new AssertionError(mode);
        }

        var patches = Json.obj(data, "patches");
        patches.put(NODE, node);
        data.put("patches", patches);
        var log = new ArrayList<String>();
        var tools =
                new Toolchains(
                        null,
                        Map.of(),
                        root.resolve(".local/toolchains/native-sdk"),
                        null,
                        null,
                        platform);
        var artifacts =
                new Artifacts(
                        new Artifacts.PatchedProfile(profile, metadata),
                        null,
                        tools,
                        root.resolve("profiles/" + id),
                        stage.resolve(mode),
                        path -> {
                            check(
                                    path.equals("/system/framework/services.jar")
                                            || mode.equals("path"),
                                    path);

                            return services;
                        },
                        log::add);
        Path output = artifacts.resolve("patched:" + NODE);

        if (mode.equals("full")) {
            var expected = new ArrayList<String>();

            for (int pass = 0; pass < 2; pass++) {
                for (Object step : steps) {
                    expected.add("Applying patch " + NODE + ": " + step);
                }
            }

            check(
                    log.stream()
                            .filter(line -> line.startsWith("Applying patch " + NODE + ":"))
                            .toList()
                            .equals(expected),
                    "plan/apply order: " + log);
        }

        return output;
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]),
                platform = Path.of(args[1]),
                services = Path.of(args[4]),
                stage = Path.of(args[5]);
        String id = args[2], abi = args[3];
        Path before = resolve(root, platform, id, abi, services, stage, "before");
        Path after = resolve(root, platform, id, abi, services, stage, "full");
        var original = NativeCore.entries(before);
        var result = NativeCore.entries(after);
        byte[] expected =
                Free731UsbGuard.apply(original.get("classes.dex"), Free731UsbGuard.Layout.SERVICES);

        check(
                Arrays.equals(expected, result.get("classes.dex")),
                "USB rewrite did not consume Navi output");

        for (var entry : original.entrySet()) {
            if (!entry.getKey().equals("classes.dex")) {
                check(
                        Arrays.equals(entry.getValue(), result.get(entry.getKey())),
                        "Changed " + entry.getKey());
            }
        }

        int helpers = 0;

        for (var entry : result.entrySet()) {
            if (entry.getKey().endsWith(".dex") && !original.containsKey(entry.getKey())) {
                for (var type :
                        new DexBackedDexFile(Opcodes.forApi(30), entry.getValue()).getClasses()) {
                    if (type.getType().equals("Lcom/voyemu/storage/UsbMountVisibility;")) {
                        helpers++;
                    }
                }
            }
        }

        check(helpers == 1, "Missing or duplicate visibility helper");
        System.out.println(
                id
                        + " "
                        + abi
                        + " "
                        + FilesSupport.hash(before)
                        + " -> "
                        + FilesSupport.hash(after));

        if (!Json.obj(OriginalNaviFixture.resolved(root, id, abi), "original")
                .containsKey("QGVehicle")) {
            for (String mode :
                    List.of(
                            "missing", "reverse", "repeat", "path", "sdk-pin", "input", "empty",
                            "pin")) {
                try {
                    resolve(
                            root,
                            platform,
                            id,
                            abi,
                            mode.equals("input") ? before : services,
                            stage,
                            mode);
                    throw new AssertionError("Accepted " + mode);
                } catch (Failure failure) {
                    String message =
                            switch (mode) {
                                case "missing", "reverse", "repeat" ->
                                        "Exact services predecessor and USB step order required";
                                case "path" -> "Exact helper and ABI required";
                                default -> "API30 original APK pin mismatch";
                            };
                    check(message.equals(failure.getMessage()), mode + ": " + failure.getMessage());
                }
            }
        } else {
            // The secondary profile builds on the pinned api30-secondary-navigation
            // predecessor artifact instead of the original services.jar.
            for (String mode :
                    List.of("input", "pin", "empty", "wrong-predecessor", "usb-pin", "repeat")) {
                try {
                    resolve(
                            root,
                            platform,
                            id,
                            abi,
                            mode.equals("input") ? before : services,
                            stage,
                            mode);
                    throw new AssertionError("Accepted " + mode);
                } catch (Failure failure) {
                    String message =
                            mode.equals("repeat")
                                    ? "Exact services predecessor and USB step order required"
                                    : "API30 original APK pin mismatch";
                    check(message.equals(failure.getMessage()), mode + ": " + failure.getMessage());
                }
            }
        }
    }
}

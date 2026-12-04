package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Verifies actual C++ draft handoff; never invokes the artifact builder or a guest. */
public final class Api30NativeFileReceiptTest {
    private record Handoff(
            ProfileRegistry.Profile profile,
            Map<String, Object> request,
            Map<String, Object> sourcePins,
            Map<String, Path> android,
            PreparationMain.PinnedInput pinned) {}

    public static void main(String[] args) throws Exception {
        if (args.length != 2) {
            throw new IllegalArgumentException("ROOT ACTUAL_TRANSPORT");
        }

        Path root = Path.of(args[0]).toRealPath(), transport = Path.of(args[1]).toRealPath();
        var request = Json.object(Json.parse(Files.readString(transport.resolve("request.json"))));
        var profile =
                new ProfileRegistry(root, Json.str(request, "profile"))
                        .get(Json.str(request, "profile"));
        Map<String, Object> sourcePins = new TreeMap<>();
        var metadata =
                Json.object(Json.parse(Files.readString(Path.of(Json.str(request, "patch_data")))));

        for (var entry : metadata.entrySet()) {
            sourcePins.put(entry.getKey(), Json.str(Json.object(entry.getValue()), "sourceSha256"));
        }

        Map<String, Path> android = androidInputs(request);
        PreparationMain.PinnedInput pinned = pinnedFile();
        var outputs =
                PreparationMain.nativeFileOutputs(request, profile, sourcePins, android, pinned);

        if (outputs.size()
                != Json.list(
                                Json.object(
                                                Json.parse(
                                                        Files.readString(
                                                                Path.of(
                                                                        Json.str(
                                                                                Json.obj(
                                                                                        request,
                                                                                        "native_files"),
                                                                                "receipt")))))
                                        .get("files"))
                        .size()) {
            throw new AssertionError("Native handoff output missing");
        }

        Path original = outputs.values().iterator().next();
        String originalPin = FilesSupport.hash(original);
        Path receipt = Path.of(Json.str(Json.obj(request, "native_files"), "receipt"));
        String text = Files.readString(receipt);
        Path scratch =
                Files.createTempDirectory(
                        root.resolve(".local/build/tmp"), "api30-native-handoff-");
        int rejected = 0;
        var handoff = new Handoff(profile, request, sourcePins, android, pinned);

        try {
            for (int mode = 0; mode < malformedModes(profile, outputs); mode++) {
                checkMalformedDraft(mode, scratch, original, outputs, text, handoff);
                rejected++;
            }

            checkMissingReceipt(handoff);
            rejected++;
            rejected += checkApi30Graph(scratch, outputs, text, handoff);
        } finally {
            FilesSupport.removeOwnedTree(scratch);
        }

        if (!FilesSupport.hash(original).equals(originalPin)) {
            throw new AssertionError("Native output mutated by consumer");
        }

        System.out.println(
                Json.write(
                        Map.of(
                                "native_files",
                                outputs.size(),
                                "malformed_handoffs_rejected",
                                rejected,
                                "native_output_mutated",
                                false,
                                "guest_started",
                                false)));
    }

    private static boolean qinggan11Graph(ProfileRegistry.Profile profile) {
        return "qinggan11".equals(profile.data().get("platform"));
    }

    private static int malformedModes(ProfileRegistry.Profile profile, Map<String, Path> outputs) {
        // The single qinggan11 node is scoped, so its profile modes follow the generic ones.
        return "passion".equals(profile.data().get("platform"))
                ? 22
                : qinggan11Graph(profile) ? 14 : outputs.size() == 4 ? 20 : 12;
    }

    private static int checkApi30Graph(
            Path scratch, Map<String, Path> outputs, String text, Handoff handoff)
            throws Exception {
        var profile = handoff.profile();
        int rejected = 0;

        if (qinggan11Graph(profile)) {
            for (boolean empty : List.of(false, true)) {
                checkPublicVisibilityRequired(empty, handoff);
                rejected++;
            }
        }

        return rejected;
    }

    private static Map<String, Path> androidInputs(Map<String, Object> request) {
        Map<String, Path> android = new TreeMap<>();

        for (var entry : Json.obj(request, "android_inputs").entrySet()) {
            Path receipt = Path.of(Json.str(Json.object(entry.getValue()), "receipt"));
            String logical = entry.getKey();
            android.put(
                    logical,
                    receipt.getParent()
                            .resolve(
                                    logical.startsWith("/vendor/")
                                            ? logical.substring(8)
                                            : logical.substring(1)));
        }

        return android;
    }

    private static PreparationMain.PinnedInput pinnedFile() {
        PreparationMain.PinnedInput pinned =
                (file, pin) -> {
                    try {
                        Failure.require(
                                Files.isRegularFile(file)
                                        && !Files.isSymbolicLink(file)
                                        && FilesSupport.hash(file).equals(pin),
                                "TEST_PIN",
                                "Pinned file differs",
                                3);

                        return file;
                    } catch (RuntimeException e) {
                        throw e;
                    } catch (Exception e) {
                        throw new RuntimeException(e);
                    }
                };

        return pinned;
    }

    private static void checkMalformedDraft(
            int mode,
            Path scratch,
            Path original,
            Map<String, Path> outputs,
            String text,
            Handoff handoff)
            throws Exception {
        var profile = handoff.profile();
        var request = handoff.request();
        var sourcePins = handoff.sourcePins();
        var android = handoff.android();
        var pinned = handoff.pinned();
        Path directory = scratch.resolve("case-" + mode);

        Files.createDirectories(directory);
        Path own = directory.resolve(original.getFileName());

        for (Path outputFile : outputs.values()) {
            Files.copy(outputFile, directory.resolve(outputFile.getFileName()));
        }

        var draft = Json.object(Json.parse(text));
        var provenance = Json.obj(draft, "profile_provenance");
        var files = new ArrayList<>(Json.list(draft.get("files")));
        var output = Json.object(files.get(0));

        switch (mode) {
            case 0 -> provenance.put("profile", "other-profile");
            case 1 -> provenance.put("native", false);
            case 2 ->
                    provenance.put(
                            "system_image_sha256",
                            "1d38dd537caa931441dc92949098b0f61b112587769877266f79f6e826822009");
            case 3 -> provenance.put("extraction_receipt_sha256", "0".repeat(64));
            case 4 -> provenance.put("machine_ready", true);
            case 5 -> provenance.put("nodes", Map.of());
            case 6 -> output.put("input", "/outside");
            case 7 -> output.put("api", 28L);
            case 8 -> output.put("id", "other");
            case 9 -> output.put("output", "../outside");
            case 10 -> Files.writeString(own, "corrupt context");
            case 11 -> draft.put("files", List.of());
            default -> {}
        }

        alterScopedNodes(mode, profile, files, output, provenance, android);
        draft.put("profile_provenance", provenance);

        if (mode != 11) {
            files.set(0, output);
            draft.put("files", files);
        }

        Path changed = directory.resolve("receipt.json");
        Files.writeString(changed, Json.write(draft));
        var selected = Json.object(Json.parse(Json.write(request)));
        selected.put(
                "native_files",
                Map.of(
                        "receipt",
                        changed.toString(),
                        "receipt_sha256",
                        FilesSupport.hash(changed)));
        boolean failed = false;

        try {
            PreparationMain.nativeFileOutputs(selected, profile, sourcePins, android, pinned);
        } catch (RuntimeException expected) {
            failed = true;
        }

        if (!failed) {
            throw new AssertionError("Malformed native handoff accepted mode" + mode);
        }
    }

    private static void alterScopedNodes(
            int mode,
            ProfileRegistry.Profile profile,
            List<Object> files,
            Map<String, Object> output,
            Map<String, Object> provenance,
            Map<String, Path> android) {
        int first = qinggan11Graph(profile) ? 12 : 20;

        if (mode == first) {
            output.remove("profile");
        } else if (mode == first + 1) {
            output.put("profile", "other-profile");
        }

        if (!qinggan11Graph(profile)) {
            alterHashNode(mode, files, provenance, android);
        }
    }

    private static void alterHashNode(
            int mode,
            List<Object> files,
            Map<String, Object> provenance,
            Map<String, Path> android) {
        if (mode >= 12 && mode <= 19) {
            int hashIndex = files.size() - 1;
            var hash = Json.object(files.get(hashIndex));

            if (mode == 12) {
                hash.remove("donor");
            }

            if (mode == 13) {
                hash.put(
                        "donor",
                        Map.of("input", "/outside", "sha256", Api30NativeFiles.MAPPING_PIN));
            }

            if (mode == 14) {
                hash.put(
                        "donor",
                        Map.of(
                                "input",
                                android.get(Api30NativeFiles.MAPPING).toString(),
                                "sha256",
                                "0".repeat(64)));
            }

            if (mode == 15) {
                hash.remove("patched_dependency");
            }

            if (mode == 16) {
                hash.put(
                        "patched_dependency",
                        Map.of("id", "selinux-services-api30", "sha256", "0".repeat(64)));
            }

            files.set(hashIndex, hash);

            if (mode == 17) {
                files.set(1, files.get(0));
            }

            if (mode == 18) {
                files.add(files.get(0));
            }

            if (mode == 19) {
                provenance.put("nodes", Map.of());
            }
        }
    }

    private static void checkMissingReceipt(Handoff handoff) throws Exception {
        var profile = handoff.profile();
        var request = handoff.request();
        var sourcePins = handoff.sourcePins();
        var android = handoff.android();
        var pinned = handoff.pinned();
        var missing = new TreeMap<>(request);

        missing.remove("native_files");
        boolean failed = false;

        try {
            PreparationMain.nativeFileOutputs(missing, profile, sourcePins, android, pinned);
        } catch (Failure expected) {
            failed = true;
        }

        if (!failed) {
            throw new AssertionError("Missing native receipt accepted");
        }
    }

    private static void checkPublicVisibilityRequired(boolean empty, Handoff handoff)
            throws Exception {
        var profile = handoff.profile();
        var request = handoff.request();
        var sourcePins = handoff.sourcePins();
        var android = handoff.android();
        var pinned = handoff.pinned();
        var changed = Json.object(profile.data());
        var patchNodes = Json.obj(changed, "patches");

        if (empty) {
            patchNodes.clear();
        } else {
            patchNodes.remove("public-qg-runtime-api30");
        }

        changed.put("patches", patchNodes);
        var incomplete =
                new ProfileRegistry.Profile(
                        profile.id(),
                        profile.revision(),
                        changed,
                        profile.resourcePrefix(),
                        profile.sourceRoot());
        var selected = new TreeMap<>(request);

        if (empty) {
            selected.remove("native_files");
        }

        boolean denied = false;

        try {
            PreparationMain.nativeFileOutputs(selected, incomplete, sourcePins, android, pinned);
        } catch (Failure expected) {
            denied = expected.code.equals("PREPARATION_NATIVE_FILE");
        }

        if (!denied) {
            throw new AssertionError(
                    "The qinggan11 graph requires public visibility even with"
                            + " missing/all-removed native graph");
        }
    }
}

package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.reference.MethodReference;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeSet;

public final class IvokaBootTest {
    private static final String STEP = "api30-ivoka-boot.json";
    private static final String HOOK = "Lcom/voyemu/ivoka/BootNotice;->";

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]), work = Path.of(args[1]);
        // The exact selections of VOYEMU_ORIGINALS_DIR bind one profile; a case of another
        // profile skips itself instead of reading the imported copies.
        String bound = OemApkInputs.selectedProfileId();
        int checked = 0;

        for (String id : List.of(args[2], args[3])) {
            if (bound != null && !bound.equals(id)) {
                System.out.println("SKIP " + id + ": the selected kit is not this profile");
                continue;
            }

            for (String target : List.of("arm", "x86")) {
                var data = OriginalNaviFixture.resolved(root, id, target);
                var registry = new ProfileRegistry(root, id, data);
                var profile = registry.get(id);
                var recipe = registry.sourceDirectory(profile);
                var originals = OemApkInputs.originals(root, profile);
                var dir = work.resolve(id).resolve(target);
                Path tools = root.resolve(".local/toolchains").toRealPath();
                var storage = new Storage(dir, dir, tools.resolve("downloads"), dir, dir, dir);
                var chain = Api30PreparedApkTest.toolchain(root, tools, storage);
                var metadata = ProfileRegistry.patchMetadata(profile);
                Artifacts.requireIvokaInstall(data);
                var producer =
                        new Artifacts(
                                new Artifacts.PatchedProfile(profile, metadata, originals),
                                storage,
                                chain,
                                recipe,
                                dir,
                                name -> {
                                    throw new AssertionError(name);
                                },
                                ignored -> {});
                var spec = Json.obj(Inputs.definitions(profile), "Ivoka");
                Path input = originals.resolve(Json.str(spec, "file"));
                NativeCore.pinned(input, Json.str(spec, "sha256"));

                if (!producer.resolve("original:Ivoka").equals(input)) {
                    throw new AssertionError("Wrong OEM input");
                }

                var ref =
                        Json.list(data.get("install")).stream()
                                .map(Json::object)
                                .filter(i -> "patched:Ivoka".equals(i.get("artifact")))
                                .findFirst()
                                .orElseThrow();
                Path output = producer.resolve(Json.str(ref, "artifact"));
                Api30PreparedApkTest.checkSignature("Ivoka", output);
                var libraries =
                        id.equals(args[2])
                                ? List.of("QGAPI")
                                : List.of("QGAPI", "QGMOD", "QGVehicle");
                verify(input, output, libraries);

                if (target.equals("arm")) {
                    rejectMutations(
                            root, input, dir, chain, profile, Json.object(metadata.get(STEP)));
                }

                registry.verifySource(profile);
                System.out.println(
                        id + " " + producer.abi + " Ivoka SHA256=" + FilesSupport.hash(output));
                checked++;
            }
        }

        if (checked == 0) {
            System.exit(77);
        }
    }

    private static void rejectMutations(
            Path root,
            Path input,
            Path work,
            Toolchains chain,
            ProfileRegistry.Profile profile,
            Map<String, Object> metadata)
            throws Exception {
        var original = NativeCore.entries(input);
        var entries = new HashMap<>(original);
        var helpers = new ArrayList<Path>();
        var patch =
                new PatchTarget.Patch(
                        profile,
                        30,
                        "arm64-v8a",
                        chain,
                        "apk",
                        "original:Ivoka",
                        input,
                        work,
                        null,
                        Map.of(),
                        entries,
                        null,
                        Map.of(),
                        helpers,
                        Map.of());
        var target =
                new PatchTarget(
                        patch,
                        root.resolve("profiles/common-qinggan-11/patches"),
                        Json.obj(metadata, "constants"),
                        false);

        Recipes.validateApi30(STEP, metadata, target);
        var invalid = new HashMap<>(metadata);
        invalid.put(
                "calls",
                List.of(Map.of("operation", "useLibraries", "args", List.of(List.of("QGAPI")))));

        reject(invalid, target, "PATCH_ASSERTION_FAILED");
        var pin = Json.str(Json.obj(Inputs.definitions(profile), "Ivoka"), "sha256");
        String foreign = "0".repeat(64);

        for (var pins : List.of(List.of(foreign), List.of(pin, foreign))) {
            invalid = new HashMap<>(metadata);
            invalid.put("constants", Map.of("original_sha256_allowlist", pins));
            reject(invalid, target, "PATCH_ASSERTION_FAILED");
        }

        if (!entries.equals(original) || !helpers.isEmpty()) {
            throw new AssertionError("Invalid metadata modified input");
        }

        var changed = new DexClasses(entries, List.of("classes2.dex", "classes3.dex"), 30);
        changed.edit(
                List.of(
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/qingai/ivoka/adapter/IvokaAdapter;->startServiceForeground(Landroid/app/Service;)V",
                                null,
                                List.of(
                                        DexEdits.Edit.replace(
                                                List.of("const-string v1, \"40\""),
                                                List.of("const-string v1, \"41\""))))));
        changed.write(entries);
        var snapshot = new HashMap<>(entries);
        reject(metadata, target, "DEX_EDIT_ANCHOR");

        if (!entries.equals(snapshot) || !helpers.isEmpty()) {
            throw new AssertionError("Validation modified input");
        }
    }

    private static void reject(Map<String, Object> metadata, PatchTarget target, String code)
            throws Exception {
        try {
            Recipes.apply(STEP, metadata, target);
            throw new AssertionError("Accepted invalid Ivoka contract");
        } catch (Failure expected) {
            if (!expected.code.equals(code)) {
                throw expected;
            }
        }
    }

    private static void verify(Path input, Path output, List<String> libraries) throws Exception {
        var original = NativeCore.entries(input);
        var entries = NativeCore.entries(output);

        original.keySet().removeIf(DexOperations::signatureEntry);
        entries.keySet().removeIf(DexOperations::signatureEntry);
        var added = new TreeSet<>(entries.keySet());
        added.removeAll(original.keySet());

        if (added.size() != 1 || !added.first().matches("classes[0-9]+[.]dex")) {
            throw new AssertionError(added);
        }

        checkNotice(entries.remove(added.first()));
        String manifest = "AndroidManifest.xml";

        if (!Arrays.equals(
                ManifestLibraries.add(original.remove(manifest), libraries),
                entries.remove(manifest))) {
            throw new AssertionError("Wrong Ivoka libraries");
        }

        var names = List.of("classes2.dex", "classes3.dex");
        var restored = new DexClasses(entries, names, 30);
        restored.edit(
                List.of(
                        undo(
                                "Lcom/qinggan/ivoka/VoiceApplication;->onCreate()V",
                                "{}",
                                "requested()V"),
                        undo(
                                "Lcom/qinggan/ivoka/VoiceApplication$BootCompleteReceiver;->onReceive(Landroid/content/Context;Landroid/content/Intent;)V",
                                "{p2}",
                                "received(Landroid/content/Intent;)V"),
                        undo(
                                "Lcom/qinggan/ivoka/service/WindowService;->onCreate()V",
                                "{p0}",
                                "created(Landroid/app/Service;)V"),
                        undo(
                                "Lcom/qinggan/qingai/ivoka/adapter/IvokaAdapter;->startServiceForeground(Landroid/app/Service;)V",
                                "{p1, v1}",
                                "prepare(Landroid/app/Service;Landroid/app/Notification$Builder;)V")));
        // Re-read debug locals from the wire format before comparing method bodies.
        restored.write(entries);
        restored = new DexClasses(entries, names, 30);
        var before = new DexClasses(original, names, 30);

        for (String name : names) {
            if (!before.classes(name).equals(restored.classes(name))) {
                throw new AssertionError("Unexpected class change");
            }

            for (String type : before.classes(name)) {
                if (!FrameworkBridgeVerifier.sameDefinition(before.get(type), restored.get(type))) {
                    throw new AssertionError(
                            type
                                    + ": "
                                    + FrameworkDexMaterializer.difference(
                                            before.get(type), restored.get(type)));
                }
            }

            entries.put(name, original.get(name));
        }

        if (!entries.keySet().equals(original.keySet())
                || entries.entrySet().stream()
                        .anyMatch(e -> !Arrays.equals(e.getValue(), original.get(e.getKey())))) {
            throw new AssertionError("Unexpected Ivoka archive edits");
        }
    }

    // Without a small icon API 30 replaces the entire notice and drops the group alert policy.
    private static void checkNotice(byte[] dex) {
        var setters = new ArrayList<String>();
        var hooks = new TreeSet<String>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            for (var method : type.getMethods()) {
                if (org.jf.dexlib2.AccessFlags.PUBLIC.isSet(method.getAccessFlags())
                        && org.jf.dexlib2.AccessFlags.STATIC.isSet(method.getAccessFlags())) {
                    hooks.add(DexEdits.descriptor(method));
                }

                for (var instruction : method.getImplementation().getInstructions()) {
                    if (instruction instanceof ReferenceInstruction reference
                            && reference.getReference() instanceof MethodReference call
                            && call.getDefiningClass()
                                    .equals("Landroid/app/Notification$Builder;")) {
                        setters.add(call.getName());
                    }
                }
            }
        }

        var expected =
                List.of(
                        "setSmallIcon",
                        "setContentTitle",
                        "setContentText",
                        "setContentIntent",
                        "setColor",
                        "setGroup",
                        "setGroupAlertBehavior",
                        "setOnlyAlertOnce");

        if (!hooks.containsAll(
                        List.of(
                                HOOK + "requested()V",
                                HOOK + "received(Landroid/content/Intent;)V",
                                HOOK + "created(Landroid/app/Service;)V",
                                HOOK
                                        + "prepare(Landroid/app/Service;Landroid/app/Notification$Builder;)V"))
                || setters.size() != expected.size()
                || !setters.containsAll(expected)) {
            throw new AssertionError("Unexpected foreground notification changes: " + setters);
        }
    }

    private static DexEdits.MethodEdit undo(String method, String registers, String call) {
        var hook = "invoke-static " + registers + ", " + HOOK + call;

        return new DexEdits.MethodEdit(
                method, null, List.of(DexEdits.Edit.replace(List.of(hook), List.of())));
    }
}

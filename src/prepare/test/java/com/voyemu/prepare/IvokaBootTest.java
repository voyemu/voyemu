package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.reference.MethodReference;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class IvokaBootTest {
    private static final String STEP = "api30-ivoka-boot.json";
    private static final String HOOK = "Lcom/voyemu/ivoka/BootNotice;->";

    public static void main(String[] args) throws Exception {
        Path input = Path.of(args[0]), root = Path.of(args[1]), platform = Path.of(args[2]);
        var profile = Json.object(Json.parse(Files.readString(root.resolve("profile.json"))));
        var definition = Json.obj(Json.obj(profile, "patches"), "Ivoka");

        if (!List.of("api30-framework-libraries.json", STEP).equals(definition.get("steps"))) {
            throw new AssertionError("Missing Ivoka boot step or QGAPI dependency");
        }

        Path recipe = root.resolve("patches").resolve(STEP);
        var metadata = Json.object(Json.parse(Files.readString(recipe)));
        metadata.put("sourceSha256", FilesSupport.hash(recipe));
        var original = NativeCore.entries(input);
        var entries = new HashMap<>(original);
        var helpers = new ArrayList<Path>();
        var patch =
                new PatchTarget.Patch(
                        new ProfileRegistry.Profile("fixture", "1", profile, ""),
                        30,
                        "arm64-v8a",
                        new Toolchains(null, Map.of(), platform.getParent(), null, null, platform),
                        "apk",
                        Json.str(definition, "input"),
                        input,
                        Path.of(args[3]),
                        null,
                        Map.of(),
                        entries,
                        null,
                        Map.of(),
                        helpers,
                        Map.of());
        var target =
                new PatchTarget(patch, recipe.getParent(), Json.obj(metadata, "constants"), false);
        Recipes.validateApi30(STEP, metadata, target);
        var invalid = new HashMap<>(metadata);
        invalid.put(
                "calls",
                List.of(Map.of("operation", "useLibraries", "args", List.of(List.of("QGAPI")))));

        try {
            Recipes.apply(STEP, invalid, target);
            throw new AssertionError("Accepted an unrelated operation");
        } catch (Failure expected) {
            if (!entries.equals(original) || !helpers.isEmpty()) {
                throw new AssertionError("Validation modified the input");
            }
        }

        Recipes.apply(STEP, metadata, target);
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

        if (!entries.equals(original)
                || helpers.size() != 1
                || Files.size(helpers.getFirst()) == 0) {
            throw new AssertionError("Unexpected helper or archive edits");
        }

        checkNotice(Files.readAllBytes(helpers.getFirst()));
        System.out.println("Ivoka boot: validated four hooks, helper DEX and full OEM round trip");
    }

    // Without a small icon API 30 replaces the entire notice and drops the group alert policy.
    private static void checkNotice(byte[] dex) {
        var setters = new ArrayList<String>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            for (var method : type.getMethods()) {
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
                        "setGroupAlertBehavior");

        if (setters.size() != expected.size() || !setters.containsAll(expected)) {
            throw new AssertionError("Unexpected foreground notification changes: " + setters);
        }
    }

    private static DexEdits.MethodEdit undo(String method, String registers, String call) {
        var hook = "invoke-static " + registers + ", " + HOOK + call;

        return new DexEdits.MethodEdit(
                method, null, List.of(DexEdits.Edit.replace(List.of(hook), List.of())));
    }
}

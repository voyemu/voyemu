package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.immutable.ImmutableDexFile;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

public final class DexSlotsTest {
    private static final String SHARED = "Lfixture/Shared;";
    private static final String EXTRA = "Lfixture/Extra;";
    private static final String FIRST = "Lfixture/First;";
    private static final String SECOND = "Lfixture/Second;";
    private static final String DONOR = "component:media-callbacks";

    private static byte[] dex(String name, int value) throws Exception {
        return FrameworkDexMaterializer.serialize(
                new ImmutableDexFile(Opcodes.forApi(30), List.of(DonorJarTest.type(name, value))));
    }

    private static void collision(DonorJarTest.Run action) throws Exception {
        try {
            action.run();
            throw new AssertionError("Expected a DEX collision");
        } catch (Failure e) {
            if (!e.code.equals("DEX_CLASS_COLLISION")) {
                throw e;
            }
        }
    }

    private static Artifacts builder(Path work, int api, Path input) throws Exception {
        var data =
                Map.<String, Object>of(
                        "android",
                                Map.of(
                                        "package",
                                        "system-images;android-" + api + ";default;x86_64"),
                        "patches",
                                Map.of(
                                        "multi",
                                        Map.of(
                                                "input",
                                                "android:/multi.jar",
                                                "type",
                                                "jar",
                                                "steps",
                                                List.of())));

        return new Artifacts(
                new Artifacts.PatchedProfile(
                        new ProfileRegistry.Profile("fixture", "test", data, ""), Map.of()),
                null,
                null,
                work,
                work,
                path -> input,
                ignored -> {});
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]), input = root.resolve("multi.jar");
        byte[] primary =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(
                                Opcodes.forApi(30),
                                List.of(
                                        DonorJarTest.type(SHARED, 1),
                                        DonorJarTest.type(FIRST, 8))));
        byte[] secondary =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(
                                Opcodes.forApi(30),
                                List.of(
                                        DonorJarTest.type(SHARED, 2),
                                        DonorJarTest.type(SECOND, 7))));
        var original = Map.of("classes.dex", primary, "classes3.dex", secondary);

        NativeCore.zip(input, original, false);
        var builder = builder(root.resolve("api30"), 30, input);
        var output = NativeCore.entries(builder.resolve("patched:multi"));

        if (!output.keySet().equals(original.keySet())
                || !original.entrySet().stream()
                        .allMatch(e -> Arrays.equals(e.getValue(), output.get(e.getKey())))) {
            throw new AssertionError("Both original definitions must stay in their DEX slots");
        }

        collision(() -> builder(root.resolve("api28"), 28, input).resolve("patched:multi"));

        // Make the second class_def refer to the first class within one DEX.
        var malformed = ByteBuffer.wrap(secondary.clone()).order(ByteOrder.LITTLE_ENDIAN);
        int definitions = malformed.getInt(100);
        malformed.putInt(definitions + 32, malformed.getInt(definitions));
        Path invalid = root.resolve("invalid.jar");
        NativeCore.zip(invalid, Map.of("classes.dex", malformed.array()), false);
        collision(() -> builder(root.resolve("invalid"), 30, invalid).resolve("patched:multi"));

        var names = List.of("classes.dex", "classes3.dex");
        var classes = builder.originalClasses(names, original, null);

        Path helper = Files.write(root.resolve("added.dex"), dex(EXTRA, 3));
        var entries = new TreeMap<>(original);
        builder.appendDexSlots(names, classes, Map.of(), List.of(helper), root, entries);

        if (!Arrays.equals(entries.get("classes4.dex"), Files.readAllBytes(helper))) {
            throw new AssertionError("Missing new helper slot");
        }

        collision(() ->
                builder.appendDexSlots(
                        names,
                        classes,
                        Map.of(DONOR, dex(SECOND, 4)),
                        List.of(),
                        root,
                        new TreeMap<>(original)));
        collision(() ->
                builder.appendDexSlots(
                        names,
                        classes,
                        Map.of(DONOR, dex(EXTRA, 5)),
                        List.of(helper),
                        root,
                        new TreeMap<>(original)));
        Path repeated = Files.write(root.resolve("repeated.dex"), dex(FIRST, 6));
        collision(() ->
                builder.appendDexSlots(
                        names,
                        classes,
                        Map.of(),
                        List.of(repeated),
                        root,
                        new TreeMap<>(original)));
        Path duplicate = Files.write(root.resolve("duplicate.dex"), dex(EXTRA, 9));
        collision(() ->
                builder.appendDexSlots(
                        names,
                        classes,
                        Map.of(),
                        List.of(helper, duplicate),
                        root,
                        new TreeMap<>(original)));
    }
}

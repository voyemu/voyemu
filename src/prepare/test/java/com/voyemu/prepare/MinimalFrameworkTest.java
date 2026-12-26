package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

/** Restores the same QG DEX using only the declared minimal OEM input tree. */
public final class MinimalFrameworkTest {
    public static void main(String[] args) throws Exception {
        // Labeled source arguments ("<profile>::<directory>") of an explicit selection pass
        // alongside the positional ones; an explicit selection never reads the imported copies, so
        // the optional framework input tree then comes from the selection or the plain argument.
        String[] plain = OemSources.positional(args);

        if (plain.length != 3 && plain.length != 4) {
            throw new IllegalArgumentException(
                    "ROOT PREVIOUS_ARTIFACT_RESULT FRESH_OUTPUT [FRAMEWORK_INPUTS]");
        }

        Path root = Path.of(plain[0]).toRealPath();
        Map<String, Object> profile =
                Json.object(
                        Json.parse(
                                Files.readString(
                                        root.resolve(
                                                "profiles/free-09-chinese-20260106-6.0.3/profile.json"))));
        Map<String, Object> definition = Json.obj(Json.obj(profile, "original"), "OEMFramework");
        Map<String, Object> pins = Json.obj(definition, "sha256");

        if (pins.size() != 51
                || Json.obj(profile, "original").containsKey("SpeechService")
                || Json.obj(profile, "original").containsKey("TtsService")) {
            throw new AssertionError("unused inputs remain required");
        }

        Path inputs =
                plain.length == 4
                        ? Path.of(plain[3])
                        : OemSources.originals(args, root, "free-09-chinese-20260106-6.0.3")
                                .resolve("framework");

        Path output = Path.of(plain[2]).toAbsolutePath();

        if (Files.exists(output)) {
            throw new AssertionError("fresh output required");
        }

        Files.createDirectories(output);
        verify(inputs, pins);
        verifyProviders(new BootClasspath(inputs, pins));
        Map<String, Object> previous =
                Json.obj(Json.object(Json.parse(Files.readString(Path.of(plain[1])))), "artifacts");

        for (String name : List.of("QGAPI", "QGMOD", "QGVehicle")) {
            Path restored = Files.createDirectory(output.resolve(name));
            Path actual = Artifacts.restoreFramework(inputs, pins, name + ".jar", restored);
            String component =
                    Map.of(
                                    "QGAPI",
                                    "framework-qgapi",
                                    "QGMOD",
                                    "framework-qgmod",
                                    "QGVehicle",
                                    "framework-qgvehicle")
                            .get(name);
            var reference = Json.obj(previous, "component:" + component);
            Path jar = Path.of(Json.str(reference, "file"));
            Path dex = jar.resolveSibling(name + ".dex");

            if (!FilesSupport.hash(jar).equals(Json.str(reference, "sha256"))
                    || Files.mismatch(jar, actual) != -1
                    || Files.mismatch(dex, restored.resolve(name + ".dex")) != -1
                    || !java.util.Arrays.equals(
                            NativeCore.entries(jar).get("classes.dex"), Files.readAllBytes(dex))) {
                throw new AssertionError("restored DEX/JAR differs: " + name);
            }

            var outputDex =
                    new org.jf.dexlib2.dexbacked.DexBackedDexFile(
                            org.jf.dexlib2.Opcodes.forApi(28),
                            Files.readAllBytes(restored.resolve(name + ".dex")));
            System.out.println(
                    name
                            + ": "
                            + NativeCore.classes(outputDex).size()
                            + " classes, JAR "
                            + FilesSupport.hash(actual));
        }

        verify(inputs, pins);

        if (!FilesSupport.tree(output)
                .keySet()
                .equals(
                        java.util.Set.of(
                                "QGAPI/QGAPI.dex",
                                "QGAPI/QGAPI.jar",
                                "QGMOD/QGMOD.dex",
                                "QGMOD/QGMOD.jar",
                                "QGVehicle/QGVehicle.dex",
                                "QGVehicle/QGVehicle.jar"))) {
            throw new AssertionError("unexpected staged input or output");
        }

        System.out.println(
                "51 unchanged OEM inputs, three identical DEX/JAR pairs, no staged files");
    }

    private static void verifyProviders(BootClasspath classpath) throws Exception {
        var boot = classpath.open("boot.oat");
        var order = BootClasspath.order(boot.getBootClassPath());

        if (order.size() != 24) {
            throw new AssertionError(order);
        }

        var providers = classpath.providers("boot.oat", boot);
        int entries = 0;
        int classes = 0;

        for (String file : order) {
            var oat = classpath.open(file);

            for (var dex : oat.getDexFiles()) {
                var provider = providers.get(entries++);

                for (String type : NativeCore.classes(dex)) {
                    if (provider.getClassDef(type) == null) {
                        throw new AssertionError("provider order differs: " + file);
                    }

                    classes++;
                }
            }
        }

        if (providers.size() != entries + boot.getDexFiles().size()) {
            throw new AssertionError("current container missing");
        }

        System.out.println(order.size() + " pairs, " + entries + " dex, " + classes + " classes");
    }

    private static void verify(Path inputs, Map<String, Object> pins) throws Exception {
        var files = FilesSupport.tree(inputs);

        if (!files.keySet().equals(pins.keySet())) {
            throw new AssertionError("inventory changed");
        }

        for (var entry : files.entrySet()) {
            if (!FilesSupport.hash(entry.getValue()).equals(pins.get(entry.getKey()))) {
                throw new AssertionError("input SHA differs");
            }
        }
    }
}

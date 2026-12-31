package com.voyemu.prepare;

import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.reference.MethodReference;
import org.jf.dexlib2.iface.reference.StringReference;

import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** OEM packaging check using pinned local A9 originals and their preparation tools. */
public final class Qinggan09NvramPackagingTest {
    static final String RUNTIME = "component:qg-runtime",
            LIBRARY = "lib/arm64-v8a/libqg_runtime.so";
    private static final String PROFILE = "free-09-chinese-20260106-6.0.3";
    private static final List<String> APKS =
            List.of(
                    "QGAnalyticsService",
                    "MessageCenter",
                    "UserSettingTracking",
                    "Video",
                    "Gallery",
                    "Bill",
                    "CloudApp",
                    "FreeBaike",
                    "HiCar");

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toRealPath();
        Path local = root.resolve(".local");
        Path work = Path.of(args[1]).toAbsolutePath();
        Path recipe = root.resolve("profiles").resolve(PROFILE);
        var data = Json.object(Json.parse(Files.readString(recipe.resolve("profile.json"))));
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        var profile =
                new ProfileRegistry.Profile(
                        PROFILE, "test", data, "voyemu/profiles/" + PROFILE + "/", root);
        var storage =
                new Storage(
                        local,
                        work.resolve("config"),
                        work.resolve("cache"),
                        work.resolve("state"),
                        work.resolve("run"),
                        work.resolve("logs"));
        var signing = Json.obj(Json.obj(manifest, "signing"), "platform");
        Path downloads = local.resolve("toolchains/downloads");
        var keyPin = Json.obj(signing, "key");
        var certPin = Json.obj(signing, "cert");
        Path key = local.resolve("toolchains/archive-" + Json.str(keyPin, "sha256") + ".blob");
        Path cert = local.resolve("toolchains/archive-" + Json.str(certPin, "sha256") + ".blob");
        var tools =
                new Toolchains(
                        storage,
                        manifest,
                        storage.sdk(),
                        key,
                        cert,
                        OemApkInputs.androidPlatform(root));
        String runtimePin = runtimePin(manifest, PROFILE);
        Path runtime = OemApkInputs.runtimeLibrary(root, runtimePin);
        var originals = Json.obj(data, "original");
        var gallery =
                Json.object(
                        Json.parse(
                                Files.readString(
                                        recipe.resolve(
                                                "components/gallery-arm64-libraries/component.json"))));
        List<String> donorPins =
                Json.obj(gallery, "externalSources").values().stream()
                        .map(value -> Json.str(Json.object(value), "sha256"))
                        .toList();
        var required = new ArrayList<>(List.of(key, cert, runtime, tools.buildTool("zipalign")));

        for (String name : APKS) {
            required.add(
                    storage.originals(PROFILE)
                            .resolve(Json.str(Json.obj(originals, name), "file")));
        }

        for (String pin : donorPins) {
            required.add(downloads.resolve("sources").resolve(pin));
        }

        for (Path file : required) {
            if (Files.notExists(file)) {
                System.out.println("SKIP missing prepared input: " + file.getFileName());
                System.exit(77);
            }
        }

        NativeCore.pinned(key, Json.str(keyPin, "sha256"));
        NativeCore.pinned(cert, Json.str(certPin, "sha256"));
        NativeCore.pinned(runtime, runtimePin);

        Path sources = storage.cache().resolve("sources");
        Files.createDirectories(sources);

        for (String pin : donorPins) {
            Path archive = downloads.resolve("sources").resolve(pin);
            NativeCore.pinned(archive, pin);
            Files.copy(archive, sources.resolve(pin));
        }

        var artifacts =
                new Artifacts(
                        profile,
                        storage,
                        tools,
                        recipe,
                        work,
                        path -> {
                            throw new AssertionError("Unexpected Android image input " + path);
                        },
                        message -> {});
        artifacts.useNativeComponent(RUNTIME, OemApkInputs.runtimeHandoff(work, runtime));

        for (String name : APKS) {
            var original = Json.obj(originals, name);
            Path input = storage.originals(PROFILE).resolve(Json.str(original, "file"));
            NativeCore.pinned(input, Json.str(original, "sha256"));
            verifyLoader(input);

            Path apk = artifacts.resolve("patched:" + name);

            try (var zip = new ZipFile(apk.toFile())) {
                ZipEntry entry = zip.getEntry(LIBRARY);

                if (entry == null || entry.getMethod() != ZipEntry.STORED) {
                    throw new AssertionError(
                            name + " is missing its uncompressed APK-local JNI shim");
                }

                try (var bytes = zip.getInputStream(entry)) {
                    if (!NativeCore.hash(bytes.readAllBytes()).equals(runtimePin)) {
                        throw new AssertionError(name + " contains a different JNI shim");
                    }
                }
            }

            Processes.run(
                    tools.buildTool("zipalign"),
                    List.of("-c", "-p", "4", apk.toString()),
                    work,
                    Duration.ofSeconds(30),
                    false);
            System.out.println(name + " APK-local ARM64 JNI verified");
        }
    }

    static String runtimePin(Map<String, Object> manifest, String profile) {
        return Json.str(
                Json.obj(Json.obj(manifest, "androidNativeComponents"), profile + "/qg-runtime"),
                "sha256");
    }

    private static void verifyLoader(Path input) throws Exception {
        boolean nativeRead = false, loadsShim = false;
        var dex = DexFileFactory.loadDexContainer(input.toFile(), Opcodes.forApi(28));

        for (String entry : dex.getDexEntryNames()) {
            for (var type : dex.getEntry(entry).getDexFile().getClasses()) {
                if (type.getType().equals("Lcom/qinggan/os/NvramNative;")) {
                    for (var method : type.getMethods()) {
                        nativeRead |=
                                method.getName().equals("native_nvramread")
                                        && method.getReturnType().equals("Ljava/lang/String;")
                                        && method.getParameterTypes().equals(List.of("I"))
                                        && (method.getAccessFlags() & 0x100) != 0;
                    }
                } else if (type.getType().equals("Lcom/qinggan/os/Runtime;")) {
                    for (var method : type.getMethods()) {
                        if (!method.getName().equals("<clinit>")
                                || method.getImplementation() == null) {
                            continue;
                        }

                        boolean name = false, loadLibrary = false;

                        for (var instruction : method.getImplementation().getInstructions()) {
                            if (instruction instanceof ReferenceInstruction reference) {
                                if (reference.getReference() instanceof StringReference text) {
                                    name |= text.getString().equals("qg_runtime");
                                } else if (reference.getReference()
                                        instanceof MethodReference call) {
                                    loadLibrary |=
                                            call.getDefiningClass().equals("Ljava/lang/System;")
                                                    && call.getName().equals("loadLibrary");
                                }
                            }
                        }

                        loadsShim |= name && loadLibrary;
                    }
                }
            }
        }

        if (!nativeRead || !loadsShim) {
            throw new AssertionError(input.getFileName() + " has a different OEM native loader");
        }
    }
}

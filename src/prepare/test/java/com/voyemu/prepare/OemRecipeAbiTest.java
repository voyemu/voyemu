package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Map;

public final class OemRecipeAbiTest {
    public static void main(String[] args) throws Exception {
        var work = Path.of(args[0]).toRealPath();
        var recipe = work.resolve("profile");
        var cache = work.resolve("cache");
        var component = recipe.resolve("components/gallery");

        Files.createDirectories(component);
        Files.createDirectories(cache.resolve("sources"));

        byte[] elf = new byte[20];
        elf[0] = 127;
        elf[1] = 'E';
        elf[2] = 'L';
        elf[3] = 'F';
        elf[4] = 2;
        elf[5] = 1;
        elf[18] = (byte) 183;
        Path source = work.resolve("codec.aar");
        NativeCore.zip(source, Map.of("jni/arm64-v8a/libcodec.so", elf), false);
        String sha = FilesSupport.hash(source);
        Files.copy(source, cache.resolve("sources").resolve(sha));
        Files.writeString(
                component.resolve("component.json"),
                Json.write(
                        Map.of(
                                "type",
                                "native-library-archive",
                                "minSdk",
                                30,
                                "output",
                                "gallery-arm64.zip",
                                "externalSources",
                                Map.of(
                                        "codec.aar",
                                        Map.of(
                                                "kind",
                                                "archive",
                                                "format",
                                                "aar",
                                                "url",
                                                "https://example.invalid/codec.aar",
                                                "sha256",
                                                sha,
                                                "bytes",
                                                Files.size(source))),
                                "libraries",
                                Map.of(
                                        "lib/arm64-v8a/libcodec.so",
                                        Map.of(
                                                "archive",
                                                "codec.aar",
                                                "entry",
                                                "jni/arm64-v8a/libcodec.so",
                                                "sha256",
                                                NativeCore.hash(elf),
                                                "bytes",
                                                elf.length)),
                                "provenance",
                                Map.of())));

        var storage = new Storage(work, work, cache, work, work, work);
        String ref = "component:gallery-arm64-libraries";
        var profile =
                profile(
                        Map.of(
                                "package", "system-images;android-30;default;x86_64",
                                "native_bridge", "android-30-x86_64"));
        var artifacts = artifacts(profile, storage, recipe, work.resolve("bridged"));
        byte[] retained =
                NativeCore.entries(artifacts.resolve(ref)).get("lib/arm64-v8a/libcodec.so");

        if (!Arrays.equals(retained, elf)) {
            throw new AssertionError("Original ARM64 codec bytes must survive x86 preparation");
        }

        try {
            artifacts(
                            profile(Map.of("package", "system-images;android-30;default;x86_64")),
                            storage,
                            recipe,
                            work.resolve("without-bridge"))
                    .resolve(ref);
            throw new AssertionError(
                    "An x86 target without Native Bridge accepted an ARM64 component");
        } catch (Failure expected) {
            if (!expected.code.equals("PROFILE_INVALID")) {
                throw expected;
            }
        }

        // The Android 9 generation has no stock x86_64 image with a translator: the contract admits
        // an ARM64 OEM recipe on an Android 11 x86_64 guest only, and an Android 9 x86_64 guest
        // that the generic target contract resolves without that recipe stops at the ARM64 archive.
        try {
            artifacts(
                    profile(
                            Map.of(
                                    "package",
                                    "system-images;android-28;default;x86_64",
                                    "native_bridge",
                                    "android-30-x86_64"),
                            Map.of(
                                    "name", "x86",
                                    "guestAbi", "x86_64",
                                    "oemRecipeAbi", "arm64-v8a")),
                    storage,
                    recipe,
                    work.resolve("android9-bridged"));
            throw new AssertionError("An Android 9 x86_64 guest accepted an ARM64 OEM recipe");
        } catch (Failure expected) {
            if (!expected.code.equals("PROFILE_INVALID")) {
                throw expected;
            }
        }

        var untranslated =
                artifacts(
                        profile(
                                Map.of("package", "system-images;android-28;default;x86_64"),
                                Map.of("name", "x86", "guestAbi", "x86_64")),
                        storage,
                        recipe,
                        work.resolve("android9-stock"));

        try {
            untranslated.resolve(ref);
            throw new AssertionError(
                    "An Android 9 x86_64 guest without a translator accepted an ARM64 component");
        } catch (Failure expected) {
            if (!expected.code.equals("GALLERY_ARM64")) {
                throw expected;
            }
        }
    }

    private static ProfileRegistry.Profile profile(Map<String, Object> android) {
        return profile(
                android, Map.of("name", "x86", "guestAbi", "x86_64", "oemRecipeAbi", "arm64-v8a"));
    }

    private static ProfileRegistry.Profile profile(
            Map<String, Object> android, Map<String, Object> target) {
        return new ProfileRegistry.Profile(
                "fixture",
                "",
                Map.of(
                        "android", android,
                        "target", target,
                        "components", Map.of("gallery-arm64-libraries", "components/gallery")),
                "");
    }

    private static Artifacts artifacts(
            ProfileRegistry.Profile profile, Storage storage, Path recipe, Path work)
            throws Exception {
        return new Artifacts(
                new Artifacts.PatchedProfile(profile, Map.of()),
                storage,
                null,
                recipe,
                work,
                path -> {
                    throw new AssertionError(
                            "The OEM archive touched an Android base file: " + path);
                },
                ignored -> {});
    }
}

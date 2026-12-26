package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;

public final class InputsTest {
    private static void sdkCompanion(Path root) throws Exception {
        String id = "companion-fixture", key = "a".repeat(64), other = "b".repeat(64);
        Storage storage =
                Storage.resolve(root.resolve("cache-home").toString(), Map.of(), "mac", root);
        Path originals = storage.originals(id);
        Path legacy = originals.resolve("sdk-companion/asset.bin");

        Files.createDirectories(legacy.getParent());
        Files.writeString(legacy, "expected companion");
        Path owner = Files.writeString(originals.resolve("owner.bin"), "owner data");
        String pin = FilesSupport.hash(legacy);
        var profile =
                new ProfileRegistry.Profile(
                        id,
                        "revision",
                        Map.of(
                                "android",
                                        Map.of(
                                                "package",
                                                "system-images;android-30;default;x86_64"),
                                "original",
                                        Map.of(
                                                "owner",
                                                        Map.of(
                                                                "file",
                                                                "owner.bin",
                                                                "sha256",
                                                                FilesSupport.hash(owner)),
                                                "derived",
                                                        Map.of(
                                                                "file",
                                                                "sdk-companion/asset.bin",
                                                                "bytes",
                                                                Files.size(legacy),
                                                                "sha256",
                                                                pin)),
                                "target",
                                        Map.of(
                                                "companionKey",
                                                key,
                                                "companion",
                                                Map.of("files", Map.of("derived", Map.of())))),
                        "unused");
        Path legacyCommon =
                storage.data().resolve("profiles/common/sdk-companion").resolve(id).resolve(key);
        Files.createDirectories(legacyCommon);
        Files.copy(legacy, legacyCommon.resolve("asset.bin"));
        Path cache = storage.data().resolve("profiles").resolve(id).resolve("sdk-companion");
        Path wrongKey = cache.resolve(other).resolve("asset.bin");
        Files.createDirectories(wrongKey.getParent());
        Files.copy(legacy, wrongKey);
        HostTestRunner.require(
                !Inputs.check(profile, storage).ok(),
                "Legacy and other cache paths cannot satisfy a companion input");

        Path selected = cache.resolve(key).resolve("asset.bin");
        Files.createDirectories(selected.getParent());
        Files.copy(legacy, selected);
        Files.delete(legacy);
        HostTestRunner.require(
                Inputs.check(profile, storage).ok(),
                "Selected cache satisfies the pinned companion input");
        var builder =
                new Artifacts(
                        new Artifacts.PatchedProfile(profile, Map.of()),
                        storage,
                        null,
                        root,
                        root.resolve("companion-artifacts"),
                        name -> null,
                        message -> {});
        HostTestRunner.require(
                builder.resolve("original:derived").equals(selected),
                "Artifact graph reads the verified cache file");
        HostTestRunner.require(
                builder.resolve("original:owner").equals(owner),
                "Owner artifact still uses imported originals");

        Path kit = root.resolve(id).resolve("payload/originals");
        Path fake = kit.resolve("sdk-companion/asset.bin");
        Files.createDirectories(fake.getParent());
        Files.copy(selected, fake);
        Path external = Files.copy(owner, kit.resolve("owner.bin"));
        Files.delete(owner);
        Files.delete(selected);
        HostTestRunner.require(
                !Inputs.check(profile, storage, kit).ok(),
                "Even identical kit and other-key files cannot replace the local companion");
        Files.copy(fake, selected);
        var externalBuilder =
                new Artifacts(
                        new Artifacts.PatchedProfile(profile, Map.of(), kit),
                        storage,
                        null,
                        root,
                        root.resolve("kit-artifacts"),
                        name -> null,
                        message -> {});
        HostTestRunner.require(
                Inputs.check(profile, storage, kit).ok()
                        && externalBuilder.resolve("original:derived").equals(selected)
                        && externalBuilder.resolve("original:owner").equals(external)
                        && Inputs.check(profile, storage, kit).ok(),
                "Only the OEM file comes from the kit, including on repeated verification");
        Files.copy(external, owner);
        Files.writeString(selected, "untrusted companion");
        Files.writeString(
                originals.getParent().resolve("receipt.json"),
                Json.write(
                        Map.of(
                                "schema",
                                1,
                                "profile",
                                id,
                                "pins",
                                Map.of("derived", FilesSupport.hash(selected)))));
        HostTestRunner.require(
                !Inputs.check(profile, storage).ok() && !Inputs.check(profile, storage, kit).ok(),
                "Neither an owner receipt nor an extra kit file can override a companion pin");
    }

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("voyemu-native-input-test-").toRealPath();

        try {
            Path owner = root.resolve("owner");
            Files.createDirectory(owner);
            Files.writeString(owner.resolve("own.txt"), "own data");
            String pin = FilesSupport.hash(owner.resolve("own.txt"));
            var profile =
                    new ProfileRegistry.Profile(
                            "own-test",
                            "own-recipe",
                            Map.of(
                                    "original",
                                    Map.of("own", Map.of("file", "own.txt", "sha256", pin))),
                            "unused");
            Storage storage =
                    Storage.resolve(root.resolve("home").toString(), Map.of(), "mac", root);
            StorageJsonTest.check(
                    !Inputs.check(profile, storage).ok() && !Files.exists(storage.data()));
            Arguments fetch =
                    Arguments.parse(
                            new String[] {"fetch", "own-test", "--input", owner.toString()});
            Map<String, Object> result = Inputs.fetch(profile, storage, fetch, null, message -> {});
            StorageJsonTest.check(
                    Boolean.TRUE.equals(result.get("changed"))
                            && Inputs.check(profile, storage).ok());
            StorageJsonTest.check(Files.readString(owner.resolve("own.txt")).equals("own data"));
            StorageJsonTest.check(
                    Boolean.FALSE.equals(
                            Inputs.fetch(profile, storage, fetch, null, message -> {})
                                    .get("changed")));
            Files.writeString(owner.resolve("own.txt"), "different data");
            Storage newStorage =
                    Storage.resolve(root.resolve("second").toString(), Map.of(), "mac", root);

            try {
                Inputs.fetch(profile, newStorage, fetch, null, message -> {});
                throw new AssertionError("Mismatch accepted");
            } catch (Failure expected) {
                if (!expected.code.equals("ORIGINAL_HASH_MISMATCH")) {
                    throw expected;
                }
            }

            StorageJsonTest.check(!Files.exists(newStorage.originals("own-test")));
            StorageJsonTest.check(Inputs.check(profile, storage).ok());
            Arguments force =
                    Arguments.parse(
                            new String[] {
                                "fetch", "own-test", "--input", owner.toString(), "--force"
                            });
            Inputs.fetch(profile, storage, force, null, message -> {});
            StorageJsonTest.check(Inputs.check(profile, storage).ok());
            StorageJsonTest.check(
                    Json.obj(profile.data(), "original")
                            .get("own")
                            .equals(Map.of("file", "own.txt", "sha256", pin)));
            sdkCompanion(root);
        } finally {
            FilesSupport.removeOwnedTree(root);
        }

        System.out.println("Owner input atomic import and local revision guards passed");
    }
}

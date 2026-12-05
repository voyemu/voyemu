package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

/**
 * A path of profile.json resolves inside its profile section or to an explicit shared resource of
 * profiles/common* of the same section, and the shared resources belong to the profile source.
 */
public final class ProfilePathTest {
    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toRealPath();
        Path profile = root.resolve("profiles/fixture");
        Path common = root.resolve("profiles/common-fixture");

        for (Path file :
                List.of(
                        profile.resolve("files/own.xml"),
                        profile.resolve("patches/own.json"),
                        profile.resolve("components/own/component.json"),
                        common.resolve("files/shared.xml"),
                        common.resolve("patches/shared/shared.json"),
                        common.resolve("components/shared/src/Main.java"),
                        root.resolve("profiles/other/files/shared.xml"))) {
            Files.createDirectories(file.getParent());
            Files.writeString(file, "x");
        }

        check(
                ProfileRegistry.path(profile, "files", "own.xml")
                        .equals(profile.resolve("files/own.xml")),
                "profile file differs");
        check(
                ProfileRegistry.path(profile, "patches", "own.json")
                        .equals(profile.resolve("patches/own.json")),
                "profile step differs");
        check(
                ProfileRegistry.path(profile, "components", "components/own")
                        .equals(profile.resolve("components/own")),
                "profile component differs");
        check(
                ProfileRegistry.path(
                                profile, "files", "voyemu/profiles/common-fixture/files/shared.xml")
                        .equals(common.resolve("files/shared.xml")),
                "shared file differs");
        check(
                ProfileRegistry.path(
                                profile,
                                "patches",
                                "voyemu/profiles/common-fixture/patches/shared/shared.json")
                        .equals(common.resolve("patches/shared/shared.json")),
                "shared step differs");
        check(
                ProfileRegistry.path(
                                profile,
                                "components",
                                "voyemu/profiles/common-fixture/components/shared")
                        .equals(common.resolve("components/shared")),
                "shared component differs");

        for (String value :
                List.of(
                        "",
                        "../fixture/files/own.xml",
                        "a/../own.xml",
                        "./own.xml",
                        "/own.xml",
                        "a\\own.xml",
                        "a:own.xml",
                        "voyemu/profiles/other/files/shared.xml",
                        "voyemu/profiles/common-fixture/patches/shared/shared.json",
                        "voyemu/profiles/common-fixture/files/../files/shared.xml",
                        "voyemu/profiles/common-fixture/files/Shared.xml",
                        "voyemu/profiles/common-fixture/files/",
                        "voyemu/profiles/common-fixture/files//shared.xml",
                        "voyemu/src/app/toolchain.json")) {
            check(rejected(profile, "files", value), "unsafe or foreign file accepted: " + value);
        }

        check(
                rejected(profile, "components", "voyemu/profiles/common-fixture/files/shared.xml"),
                "file accepted as a component");
        // A shared step selects its handler by its name within its patches directory.
        check(
                ProfileRegistry.stepName(
                                        "voyemu/profiles/common-fixture/patches/shared/shared.json")
                                .equals("shared/shared.json")
                        && ProfileRegistry.stepName("own.json").equals("own.json"),
                "step handler name differs");
        boolean foreignStep = false;

        try {
            ProfileRegistry.stepName("voyemu/profiles/common-fixture/files/shared.json");
        } catch (Failure expected) {
            foreignStep = expected.code.equals("PROFILE_PATH");
        }

        check(foreignStep, "step of another section accepted");
        Files.createLink(common.resolve("files/hard.xml"), common.resolve("files/shared.xml"));

        if (common.getFileSystem().supportedFileAttributeViews().contains("unix")) {
            check(
                    rejected(profile, "files", "voyemu/profiles/common-fixture/files/shared.xml"),
                    "hard-linked shared file accepted");
        }

        Files.delete(common.resolve("files/hard.xml"));
        Files.createSymbolicLink(common.resolve("files/linked.xml"), Path.of("shared.xml"));
        check(
                rejected(profile, "files", "voyemu/profiles/common-fixture/files/linked.xml"),
                "linked shared file accepted");
        Files.delete(common.resolve("files/linked.xml"));
        Files.createSymbolicLink(
                common.resolve("components/shared/src/Linked.java"), Path.of("Main.java"));
        check(
                rejected(profile, "components", "voyemu/profiles/common-fixture/components/shared"),
                "component tree with a link accepted");
        Files.delete(common.resolve("components/shared/src/Linked.java"));

        // A shared file that the definition names belongs to the source of the profile.
        Files.writeString(
                profile.resolve("profile.json"),
                "{\"schema\":1,\"files\":{\"shared\":"
                        + "{\"file\":\"voyemu/profiles/common-fixture/files/shared.xml\"}}}");
        ProfileRegistry registry = new ProfileRegistry(root, "fixture");
        var selected = registry.get("fixture");
        registry.verifySource(selected);
        Files.writeString(common.resolve("files/shared.xml"), "changed");
        check(rejectedSource(registry, selected), "changed shared file accepted");
        System.out.println("Profile paths confined; shared resources pinned with the profile");
    }

    private static boolean rejected(Path profile, String section, String value) {
        try {
            ProfileRegistry.path(profile, section, value);
        } catch (Failure expected) {
            // The resolver and the confinement and tree checks that it applies.
            return List.of("PROFILE_PATH", "PATH_INVALID", "PATH_SYMLINK", "INPUT_TREE_INVALID")
                    .contains(expected.code);
        } catch (Exception other) {
            return false;
        }

        return false;
    }

    private static boolean rejectedSource(ProfileRegistry registry, ProfileRegistry.Profile profile)
            throws Exception {
        try {
            registry.verifySource(profile);
        } catch (Failure expected) {
            return true;
        }

        return false;
    }

    private static void check(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }
}

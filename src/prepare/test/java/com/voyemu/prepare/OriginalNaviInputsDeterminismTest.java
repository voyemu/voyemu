package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * The Original Navi recipes build framework and services chains from pinned SDK inputs and own
 * sources, so their allowlists stay empty. Two fresh builds of every source profile that declares
 * the shared EGL step must agree byte for byte.
 */
public final class OriginalNaviInputsDeterminismTest {
    private static void require(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 5, "ROOT PLATFORM FRAMEWORK_JAR SERVICES_JAR STAGE required");
        Path root = Path.of(args[0]),
                platform = Path.of(args[1]),
                framework = Path.of(args[2]),
                services = Path.of(args[3]),
                stage = Path.of(args[4]);
        Files.createDirectories(stage);
        List<String> profiles = TestProfiles.declaringAll(root, "original-navi-egl");
        require(profiles.size() == 2, "both Free Navi profiles required: " + profiles);

        for (String profileId : profiles) {
            var profile = new ProfileRegistry(root, profileId).get(profileId);
            var tools =
                    new Toolchains(
                            null,
                            Map.of(),
                            root.resolve(".local/toolchains/native-sdk"),
                            null,
                            null,
                            platform);
            List<String> references = new ArrayList<>();
            references.add("component:view-observation");

            if (Json.obj(profile.data(), "patches").containsKey("api30-secondary-navigation")) {
                references.add("patched:api30-secondary-navigation");
            }

            references.add("patched:original-navi-framework");
            references.add("patched:original-navi-services");
            List<List<String>> builds = new ArrayList<>();

            for (String build : List.of("first", "second")) {
                var artifacts =
                        new Artifacts(
                                new Artifacts.PatchedProfile(
                                        profile, ProfileRegistry.patchMetadata(profile)),
                                null,
                                tools,
                                root.resolve("profiles/" + profileId),
                                stage.resolve(profileId).resolve(build),
                                path ->
                                        switch (path) {
                                            case "/system/framework/framework.jar" -> framework;
                                            case "/system/framework/services.jar" -> services;
                                            default ->
                                                    throw new AssertionError(
                                                            "Unexpected Android read: " + path);
                                        },
                                line -> {});
                List<String> hashes = new ArrayList<>();

                for (String reference : references) {
                    hashes.add(FilesSupport.hash(artifacts.resolve(reference)));
                }

                builds.add(hashes);
            }

            require(
                    builds.get(0).equals(builds.get(1)),
                    profileId + " two builds of the Original Navi inputs differ: " + builds);
            System.out.println(
                    "PASS " + profileId + " two builds agree byte for byte: " + builds.get(0));
        }
    }
}

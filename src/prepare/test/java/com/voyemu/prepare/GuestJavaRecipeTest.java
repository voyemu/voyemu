package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.TreeMap;

public final class GuestJavaRecipeTest {
    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static Path profile(Path root, String id, Boolean local) throws Exception {
        Path directory = root.resolve("profiles/" + id);

        Files.createDirectories(directory);
        Map<String, Object> data = new LinkedHashMap<>();
        data.put("schema", 1);
        data.put("android", Map.of("package", "system-images;android-30;default;arm64-v8a"));
        data.put("components", Map.of("native", "components/native"));
        data.put("patches", Map.of());

        if (local != null) {
            data.put("local", local);
        }

        Files.writeString(directory.resolve("profile.json"), Json.write(data));
        Path nativeComponent = Files.createDirectories(directory.resolve("components/native"));
        Files.writeString(
                nativeComponent.resolve("component.json"),
                Json.write(
                        Map.of(
                                "type",
                                "native",
                                "externalSources",
                                Map.of(
                                        "src/test.cpp",
                                        Map.of(
                                                "url",
                                                "http://invalid",
                                                "sha256",
                                                "0".repeat(64))))));

        return directory;
    }

    private static GuestJava.Unit unit(Path profile, String name) throws Exception {
        Path source = profile.resolve("patches/" + name + "/src");

        Files.createDirectories(source);
        Files.writeString(
                source.resolve(name + ".java"),
                "package fixture; public class " + name + " { public int value() { return 1; } }");

        return new GuestJava.Unit(source, 30);
    }

    private static Path writeTemporary(Path root, byte[] bytes) throws Exception {
        Path file = Files.createTempFile(root, "resources", ".apk");

        Files.write(file, bytes);

        return file;
    }

    private static void components(Path ordinary) throws Exception {
        // A target-only APK component whose source compiles with the R class of its resources.
        Path app = Files.createDirectories(ordinary.resolve("components/app"));

        Files.writeString(
                app.resolve("component.json"),
                Json.write(Map.of("type", "apk", "minSdk", 28, "targetSdk", 30)));
        Files.writeString(
                app.resolve("AndroidManifest.xml"),
                "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\""
                        + " package=\"fixture.app\"/>");
        Files.createDirectories(app.resolve("res/values"));
        Files.writeString(
                app.resolve("res/values/strings.xml"),
                "<resources><string name=\"name\">App</string></resources>");
        Files.createDirectories(app.resolve("src/fixture/app"));
        Files.writeString(
                app.resolve("src/fixture/app/Main.java"),
                "package fixture.app; public class Main { public int name() { return"
                        + " R.string.name; } }");
        Path overlay = Files.createDirectories(ordinary.resolve("components/overlay"));
        Files.writeString(
                overlay.resolve("component.json"),
                Json.write(Map.of("type", "apk", "minSdk", 28, "targetSdk", 30)));
        Files.writeString(
                overlay.resolve("AndroidManifest.xml"),
                "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\""
                        + " package=\"fixture.overlay\"/>");
        Files.createDirectories(overlay.resolve("res/values"));
        Files.writeString(
                overlay.resolve("res/values/strings.xml"),
                "<resources><string name=\"name\">Overlay</string></resources>");
        Map<String, Object> ordinaryData =
                Json.object(Json.parse(Files.readString(ordinary.resolve("profile.json"))));
        ordinaryData.put("recipe", Map.of("components", Map.of("overlay", "components/overlay")));
        ordinaryData.put(
                "targets",
                Map.of(
                        "x86",
                        Map.of("recipe", Map.of("components", Map.of("app", "components/app")))));
        Files.writeString(ordinary.resolve("profile.json"), Json.write(ordinaryData));
    }

    public static void main(String[] args) throws Exception {
        Path sdk = Path.of(args[0]), root = Files.createDirectories(Path.of(args[1])).toRealPath();
        Path platform = Path.of(args[2]);
        Path source = root.resolve("src/app");

        Files.createDirectories(source);
        Map<String, Object> manifest =
                Map.of(
                        "sdk",
                        Map.of(
                                "compileSdk",
                                34,
                                "buildTools",
                                "36.1.0",
                                "platformJar",
                                Map.of("sha256", FilesSupport.hash(platform))));
        Files.writeString(source.resolve("toolchain.json"), Json.write(manifest));
        Path observer = root.resolve("src/guest/android/api");
        Files.createDirectories(observer);
        Files.writeString(
                observer.resolve("Observer.java"), "package fixture; public class Observer {}");

        String localId = "a-local", defaultId = "b-public", publicId = "c-public";
        Path local = profile(root, localId, true);
        Path ordinary = profile(root, defaultId, null);
        Path published = profile(root, publicId, false);
        GuestJava.Unit localUnit = unit(local, "LocalOnly");
        GuestJava.Unit ordinaryUnit = unit(ordinary, "Ordinary");
        GuestJava.Unit publicUnit = unit(published, "Published");
        GuestJava.Unit sharedUnit = unit(local, "Shared");
        unit(ordinary, "Shared");
        components(ordinary);
        Path app = ordinary.resolve("components/app"),
                overlay = ordinary.resolve("components/overlay");
        ProfileRegistry registry = new ProfileRegistry(root);
        check(registry.list().size() == 3, "the source registry still exposes local profiles");

        Path localRoot = root.resolve(".local");
        Storage storage =
                new Storage(
                        localRoot,
                        localRoot.resolve("toolchains"),
                        localRoot.resolve("toolchains/downloads"),
                        localRoot.resolve("work"),
                        localRoot.resolve("work/tmp"),
                        localRoot.resolve("work/logs"));
        ProfileRegistry selected = new ProfileRegistry(root, localId);
        var profile = selected.get(localId);
        Artifacts artifacts =
                new Artifacts(
                        profile,
                        storage,
                        new Toolchains(storage, manifest, sdk, null, null, platform),
                        selected.sourceDirectory(profile),
                        root.resolve("local-preparation"),
                        logical -> {
                            throw new AssertionError("Unexpected Android input: " + logical);
                        },
                        ignored -> {});
        check(
                artifacts.guestJavaUnits(new TreeMap<>()).contains(localUnit),
                "selected local preparation retains its Java unit");
        check(
                Files.isRegularFile(
                        GuestJava.dex(localUnit, platform, root.resolve("local-dex"))
                                .resolve("classes.dex")),
                "selected local Java preparation still compiles");

        Path output = root.resolve("recipe");
        GuestJavaRecipe.main(
                new String[] {
                    root.toString(),
                    sdk.toString(),
                    output.toString(),
                    "--platform",
                    platform.toString()
                });
        // The recipe writes the tree that the workflow packs into android-java.zip.
        check(
                !Files.exists(output.resolve("android-java.zip")),
                "the recipe leaves packing to the ZIP packer");
        Map<String, byte[]> entries = new TreeMap<>();

        for (var file : FilesSupport.tree(output.resolve("android-java")).entrySet()) {
            entries.put(file.getKey(), Files.readAllBytes(file.getValue()));
        }

        String indexText = new String(entries.get("index.json"), StandardCharsets.UTF_8);
        Map<String, Object> index = Json.object(Json.parse(indexText));
        check(
                entries.containsKey(GuestJava.key(ordinaryUnit, platform) + "/classes.dex"),
                "a profile without local metadata is exported");
        check(
                entries.containsKey(GuestJava.key(publicUnit, platform) + "/classes.dex"),
                "an explicitly nonlocal profile is exported");
        check(
                !entries.containsKey(GuestJava.key(localUnit, platform) + "/classes.dex"),
                "a local profile unit must not be exported");
        check(!indexText.contains(localId), "the public ZIP index must not name a local profile");
        check(
                Json.str(Json.obj(index, GuestJava.key(sharedUnit, platform)), "profile")
                        .equals(defaultId),
                "a shared unit is indexed by its public profile");
        check(entries.containsKey("observer/classes.dex"), "the observer is still exported");
        // The resource APK of the APK component is exported by its resource key, and its own
        // source by a unit key that names those resources.
        String resources = GuestJava.resourceKey(app, 28, 30, platform);
        GuestJava.Unit appUnit =
                new GuestJava.Unit(app.resolve("src"), GuestJava.COMPILE_ONLY, null, resources, 28);
        byte[] resourceApk = entries.get(resources + "/resources.apk");
        check(resourceApk != null, "the resource APK of an APK component is exported");
        check(
                NativeCore.entries(writeTemporary(root, resourceApk)).containsKey("resources.arsc"),
                "the exported resource APK holds the linked resource table");
        check(
                Json.obj(index, resources).containsKey("resources"),
                "the index names the component of the resources");
        check(
                entries.containsKey(GuestJava.key(appUnit, platform) + "/classes.dex"),
                "the own source of an APK component is exported with its resource key");
        String overlayKey = GuestJava.resourceKey(overlay, 28, 30, platform);
        check(
                entries.containsKey(overlayKey + "/resources.apk"),
                "the resource APK of a shared recipe component is exported");
        // A developer asset may also hold the local profiles.
        Path developer = root.resolve("developer");
        GuestJavaRecipe.main(
                new String[] {
                    root.toString(),
                    sdk.toString(),
                    developer.toString(),
                    "--platform",
                    platform.toString(),
                    "local"
                });
        check(
                Files.isRegularFile(
                        developer.resolve(
                                "android-java/"
                                        + GuestJava.key(localUnit, platform)
                                        + "/classes.dex")),
                "a developer asset exports the local profiles");
        System.out.println("PASS GuestJavaRecipeTest");
    }
}

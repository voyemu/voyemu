package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * The android-java recipe: compiles the guest Java units of every public profile and the UI
 * observer with javac and D8 of the JDK it runs on, links the resources of their APK components
 * with aapt2 and writes the tree OUTPUT/android-java with KEY/classes*.dex, KEY/resources.apk,
 * observer/classes.dex and index.json, which src/dev/package/android-java.cmake packs into
 * android-java.zip with the ZIP packer. An explicit platform selects the standalone platform JAR; a
 * final "local" includes profiles marked local, for an asset that a developer builds and uses only
 * on their own machine. No OEM input is read.
 */
public final class GuestJavaRecipe {
    private GuestJavaRecipe() {}

    public static void main(String[] args) throws Exception {
        // The reviewed build sandbox supplies a complete SDK. A source build supplies the
        // platform separately. Never infer a second location from a missing input.
        boolean explicit = args.length >= 5 && args[3].equals("--platform");
        int required = explicit ? 5 : 3;
        boolean localProfiles = args.length == required + 1 && args[required].equals("local");

        Failure.require(
                args.length == required || localProfiles,
                "ANDROID_JAVA_RECIPE",
                "ROOT SDK OUTPUT [--platform JAR] [local] required",
                2);
        generate(
                args,
                localProfiles,
                explicit ? Path.of(args[4]).toAbsolutePath().normalize() : null);
    }

    private static void generate(String[] args, boolean localProfiles, Path platform)
            throws Exception {
        Path root = Path.of(args[0]).toRealPath(),
                sdk = Path.of(args[1]).toAbsolutePath().normalize(),
                output = Path.of(args[2]).toAbsolutePath().normalize();

        Failure.require(
                !output.startsWith(root.resolve(".local/toolchains"))
                        && !Files.exists(output, LinkOption.NOFOLLOW_LINKS),
                "ANDROID_JAVA_RECIPE",
                "Fresh output required",
                2);
        Path local = root.resolve(".local");
        Storage storage =
                new Storage(
                        local,
                        local.resolve("toolchains"),
                        local.resolve("toolchains/downloads"),
                        local.resolve("work"),
                        local.resolve("work/tmp"),
                        local.resolve("work/logs"));
        var manifest =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        Toolchains tools = new Toolchains(storage, manifest, sdk, null, null, platform);
        NativeCore.pinned(
                tools.platform(),
                Json.str(Json.obj(Json.obj(manifest, "sdk"), "platformJar"), "sha256"));
        ProfileRegistry registry = new ProfileRegistry(root);
        AudioPolicyGuard.useHelperSource(root.resolve(AudioPolicyGuard.HELPER_DIRECTORY));
        Path work = output.resolveSibling("." + output.getFileName() + ".work");
        remove(work);
        Storage.directory(output);
        Map<String, Object> index = new TreeMap<>();
        Map<String, byte[]> entries = new TreeMap<>();

        for (ProfileRegistry.Profile profile : registry.list()) {
            if (!localProfiles && Boolean.TRUE.equals(profile.data().get("local"))) {
                continue;
            }

            Artifacts artifacts =
                    new Artifacts(
                            withRecipeComponents(profile),
                            storage,
                            tools,
                            registry.sourceDirectory(profile),
                            work.resolve(profile.id()),
                            logical -> {
                                throw new Failure(
                                        "ANDROID_JAVA_RECIPE",
                                        "Guest Java reads no Android input: " + logical,
                                        5);
                            },
                            System.err::println);
            int count = 0;
            Map<String, Path> resources = new TreeMap<>();
            List<GuestJava.Unit> units = artifacts.guestJavaUnits(resources);
            putResources(profile, resources, work, index, entries);

            for (GuestJava.Unit unit : units) {
                String key = GuestJava.key(unit, tools.platform());

                if (index.containsKey(key)) {
                    continue;
                }

                Path dex =
                        GuestJava.compile(
                                unit, tools.platform(), work.resolve(profile.id() + "-" + count++));

                for (var file : FilesSupport.tree(dex).entrySet()) {
                    entries.put(key + "/" + file.getKey(), Files.readAllBytes(file.getValue()));
                }

                Map<String, Object> entry = new LinkedHashMap<>();
                entry.put("profile", profile.id());
                entry.put(
                        "unit",
                        (unit.root().startsWith(work) ? work : root)
                                .relativize(unit.root())
                                .toString()
                                .replace('\\', '/'));
                entry.put("api", unit.api());
                index.put(key, entry);
                System.err.println("Compiled " + profile.id() + " " + unit.root() + " " + key);
            }
        }

        // The UI observer of src/guest/android/api without its host tests, which build reads when
        // the Java runtime of preparation has no javac.
        Path observer = work.resolve("observer/source");
        Map<String, Object> observerSources = new TreeMap<>();
        Storage.directory(observer);

        try (var files = Files.list(root.resolve("src/guest/android/api"))) {
            for (Path file : files.sorted().toList()) {
                String name = file.getFileName().toString();

                if (name.endsWith(".java") && !name.endsWith("Test.java")) {
                    Files.copy(file, observer.resolve(name));
                    observerSources.put(name, FilesSupport.hash(file));
                }
            }
        }

        Path observerDex =
                GuestJava.compile(
                        new GuestJava.Unit(observer, 28),
                        tools.platform(),
                        work.resolve("observer/work"));

        for (var file : FilesSupport.tree(observerDex).entrySet()) {
            entries.put("observer/" + file.getKey(), Files.readAllBytes(file.getValue()));
        }

        Map<String, Object> observerEntry = new LinkedHashMap<>();
        observerEntry.put("api", 28);
        observerEntry.put("sources", observerSources);
        index.put("observer", observerEntry);
        entries.put("index.json", (Json.write(index) + "\n").getBytes(StandardCharsets.UTF_8));
        Path tree = output.resolve("android-java");

        for (var entry : entries.entrySet()) {
            NativeCore.safeEntry(entry.getKey());
            Path file = Storage.confined(tree, entry.getKey());
            Storage.directory(file.getParent());
            Files.write(file, entry.getValue());
        }

        remove(work);
    }

    // The archive supplies components from the shared recipe and from every build target.
    private static ProfileRegistry.Profile withRecipeComponents(ProfileRegistry.Profile profile) {
        var data = profile.data();
        var components = Json.object(data.getOrDefault("components", Map.of()));
        var targets = Json.object(data.getOrDefault("targets", Map.of()));
        var recipes = new ArrayList<Map<String, Object>>();

        recipes.add(Json.object(data.getOrDefault("recipe", Map.of())));

        for (var target : targets.values()) {
            recipes.add(Json.object(Json.object(target).getOrDefault("recipe", Map.of())));
        }

        for (var recipe : recipes) {
            for (var entry : Json.object(recipe.getOrDefault("components", Map.of())).entrySet()) {
                if (entry.getValue() == null) {
                    continue;
                }

                var previous = components.putIfAbsent(entry.getKey(), entry.getValue());
                Failure.require(
                        previous == null || previous.equals(entry.getValue()),
                        "ANDROID_JAVA_RECIPE",
                        "Recipe component id refers to different sources: " + entry.getKey(),
                        2);
            }
        }

        var union = new LinkedHashMap<>(data);
        union.put("components", components);

        return new ProfileRegistry.Profile(
                profile.id(),
                profile.revision(),
                union,
                profile.resourcePrefix(),
                profile.sourceRoot());
    }

    // Puts the resource APK of every resource key that the index does not hold yet into entries as
    // KEY/resources.apk and indexes it with its profile and component.
    private static void putResources(
            ProfileRegistry.Profile profile,
            Map<String, Path> resources,
            Path work,
            Map<String, Object> index,
            Map<String, byte[]> entries)
            throws Exception {
        for (var resource : resources.entrySet()) {
            if (index.containsKey(resource.getKey())) {
                continue;
            }

            entries.put(
                    resource.getKey() + "/resources.apk", Files.readAllBytes(resource.getValue()));
            Map<String, Object> entry = new LinkedHashMap<>();
            entry.put("profile", profile.id());
            entry.put(
                    "resources",
                    work.relativize(resource.getValue().getParent()).toString().replace('\\', '/'));
            index.put(resource.getKey(), entry);
            System.err.println("Linked " + profile.id() + " " + resource.getKey());
        }
    }

    private static void remove(Path path) throws Exception {
        if (Files.exists(path, LinkOption.NOFOLLOW_LINKS)) {
            try (var walk = Files.walk(path)) {
                for (Path p : walk.sorted(Comparator.reverseOrder()).toList()) {
                    Files.delete(p);
                }
            }
        }
    }
}

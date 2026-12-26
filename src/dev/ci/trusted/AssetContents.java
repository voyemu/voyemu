import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.TreeMap;
import java.util.zip.Adler32;
import java.util.zip.ZipFile;

// Validate inside the worker, before any installer consumes a candidate or a public download.
@SuppressWarnings("DefaultPackage")
final class AssetContents extends AssetProtocol {
    static void check(Path root, String kind, Path output, Path work) throws Exception {
        switch (kind) {
            case "android-java" ->
                    android(root, output.resolve("android-java.zip"), work.resolve("android"));
            case "java-helper" ->
                    helper(root, output.resolve("java-helper.zip"), work.resolve("helper"));
            case "java-runtime" -> {
                Object pins =
                        field(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), "javaRuntime");

                for (String host : List.of("linux-x64", "darwin-arm64", "win32-x64")) {
                    Path tree = work.resolve(host);
                    unzip(output.resolve("java-runtime-" + host + ".zip"), tree);
                    runtime(pins, host, tree);
                }
            }
            default -> {}
        }
    }

    static void runtime(Object pins, String host, Path tree) throws Exception {
        Path image = tree.resolve("java-runtime");

        require(files(tree).equals(files(image)), "Foreign runtime root");
        var modules = new HashSet<>((List<?>) field(pins, "modules"));
        var release = Files.readAllLines(image.resolve("release"));
        String version = text(pins, "version").split("[+]")[0];
        require(
                release.size() == 2 && release.contains("JAVA_VERSION=\"" + version + "\""),
                "Wrong runtime version");
        String line =
                release.stream()
                        .filter(l -> l.startsWith("MODULES=\"") && l.endsWith("\""))
                        .findFirst()
                        .orElse("");
        require(
                line.length() > 10
                        && modules.equals(Set.of(line.substring(9, line.length() - 1).split(" "))),
                "Wrong release modules");

        for (String n : List.of("LICENSE", "ASSEMBLY_EXCEPTION", "ADDITIONAL_LICENSE_INFO")) {
            regular(image.resolve("legal/java.base/" + n));
        }

        boolean win = host.equals("win32-x64");
        Path launcher = image.resolve(win ? "bin/java.exe" : "bin/java");
        regular(launcher);
        regular(
                image.resolve(
                        switch (host) {
                            case "linux-x64" -> "lib/server/libjvm.so";
                            case "darwin-arm64" -> "lib/server/libjvm.dylib";
                            case "win32-x64" -> "bin/server/jvm.dll";
                            default -> throw new IllegalStateException("Wrong runtime host");
                        }));

        try (var in = Files.newInputStream(launcher)) {
            var header = ByteBuffer.wrap(in.readNBytes(4096)).order(ByteOrder.LITTLE_ENDIAN);
            boolean architecture =
                    switch (host) {
                        case "linux-x64" ->
                                header.getInt(0) == 0x464c457f
                                        && header.get(4) == 2
                                        && header.getShort(18) == 62;
                        case "darwin-arm64" ->
                                header.getInt(0) == 0xfeedfacf && header.getInt(4) == 0x100000c;
                        default -> {
                            int pe = header.getInt(60);
                            yield header.getShort(0) == 0x5a4d
                                    && pe > 0
                                    && pe <= header.limit() - 6
                                    && header.getInt(pe) == 0x4550
                                    && header.getShort(pe) == (short) 0x8664;
                        }
                    };
            require(architecture, "Wrong runtime architecture");
        }

        String jimage = System.getProperty("java.home") + "/bin/jimage";
        String listing = run(image, jimage, "list", "lib/modules");
        var found = new HashSet<String>();

        for (String row : listing.lines().toList()) {
            if (row.startsWith("Module: ")) {
                require(found.add(row.substring(8)), "Duplicate module");
            }
        }

        require(
                found.equals(modules) && listing.contains("java/lang/Object.class"),
                "Wrong module image");
        require(
                !run(image, jimage, "verify", "lib/modules").contains("Invalid"),
                "Damaged module image");
    }

    static void helper(Path root, Path zip, Path tree) throws Exception {
        unzip(zip, tree);
        Object receipt = AssetPins.read(tree.resolve("build-receipt.json"));
        Path jar = tree.resolve("voyemu-java-helper.jar");
        require(
                text(receipt, "kind").equals("java-preparation-helper")
                        && text(receipt, "java_release").equals("25")
                        && text(receipt, "sha256").equals(digest(jar))
                        && text(receipt, "bytes").equals(Long.toString(Files.size(jar))),
                "Helper receipt");

        try (var z = new ZipFile(jar.toFile())) {
            var main = z.getEntry("com/voyemu/prepare/PreparationMain.class");
            require(main != null && main.getSize() > 8, "Helper entry point");
        }

        var expected = new HashSet<>(Set.of(jar, tree.resolve("build-receipt.json")));

        for (Object lib : (List<?>) AssetPins.read(root.resolve("src/prepare/libraries.json"))) {
            Path path = tree.resolve("lib").resolve(name(text(lib, "filename")));
            require(expected.add(path) && digest(path).equals(text(lib, "sha256")), "Library pin");
        }

        require(expected.equals(new HashSet<>(files(tree))), "Unexpected helper file");
    }

    // Recompute from the reviewed source tree, not the archive's own (possibly truncated)
    // index. GuestJavaRecipe enumerates public profiles, merging every target recipe, and
    // derives the actual keys with the pinned platform, external sources and build tools.
    static Path androidReference(Path root, Path work) throws Exception {
        Path tools = root.resolve(".local/toolchains"), sdk = tools.resolve("java-sdk");
        String version =
                name(text(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), "sdk", "buildTools"));
        String libs = tools + "/java/libraries/*:" + sdk + "/build-tools/" + version + "/lib/*";
        String bin = System.getProperty("java.home") + "/bin/";
        Path classes = work.resolve("classes"), output = work.resolve("reference");
        var compile =
                new java.util.ArrayList<>(
                        List.of(
                                bin + "javac",
                                "-J-Xmx1g",
                                "-J-XX:ActiveProcessorCount=2",
                                "--release",
                                "25",
                                "-encoding",
                                "UTF-8",
                                "-proc:none",
                                "-nowarn",
                                "-cp",
                                libs,
                                "-d",
                                classes.toString()));

        for (Path source : files(root.resolve("src/prepare/java"))) {
            if (source.toString().endsWith(".java")) {
                compile.add(source.toString());
            }
        }

        run(root, compile.toArray(String[]::new));
        run(
                root,
                bin + "java",
                "-XX:ActiveProcessorCount=2",
                "-Xmx1g",
                "-cp",
                classes + ":" + libs,
                "com.voyemu.prepare.GuestJavaRecipe",
                root.toString(),
                sdk.toString(),
                output.toString());

        return output.resolve("android-java");
    }

    static void android(Path root, Path zip, Path tree) throws Exception {
        unzip(zip, tree);
        Path index = tree.resolve("index.json");
        var entries = map(AssetPins.read(index));
        var expected = new HashSet<>(Set.of(index));
        var sources = new TreeMap<String, String>();

        try (var stream = Files.list(root.resolve("src/guest/android/api"))) {
            for (var p : stream.toList()) {
                String n = p.getFileName().toString();

                if (n.endsWith(".java") && !n.endsWith("Test.java")) {
                    sources.put(n, digest(p));
                }
            }
        }

        require(
                !sources.isEmpty()
                        && sources.equals(field(entries, "observer", "sources"))
                        && text(entries, "observer", "api").equals("28"),
                "Observer inputs");
        Path reference =
                androidReference(root, Files.createTempDirectory(tree.getParent(), "recipe-"));
        require(
                entries.equals(AssetPins.read(reference.resolve("index.json"))),
                "Android recipe index");
        var required = new HashSet<Path>();

        for (Path file : files(reference)) {
            Path actual = tree.resolve(reference.relativize(file));
            require(
                    required.add(actual)
                            && (actual.equals(index) || Files.mismatch(file, actual) == -1),
                    "Android recipe bytes");
        }

        require(required.equals(new HashSet<>(files(tree))), "Android recipe extent");
        int units = 0, resources = 0;

        for (var item : entries.entrySet()) {
            String key = valid((String) item.getKey(), "observer|" + HASH);
            var desc = map(item.getValue());
            Path dir = tree.resolve(key);

            if (!key.equals("observer")) {
                regular(
                        root.resolve("profiles")
                                .resolve(name(text(desc, "profile")))
                                .resolve("profile.json"));
            }

            if (desc.containsKey("resources")) {
                Path apk = dir.resolve("resources.apk");
                expected.add(apk);

                try (var resource = new ZipFile(apk.toFile())) {
                    var manifest = resource.getEntry("AndroidManifest.xml");
                    require(
                            manifest != null
                                    && manifest.getSize() > 8
                                    && resource.stream()
                                            .noneMatch(e -> e.getName().endsWith(".dex")),
                            "Resource APK");
                }

                resources++;
            } else {
                if (!key.equals("observer")) {
                    require(
                            !text(desc, "unit").isBlank()
                                    && Integer.parseInt(text(desc, "api")) > 0,
                            "Java unit");
                    units++;
                }

                dexFiles(dir, expected);
            }
        }

        require(
                units > 0 && resources > 0 && expected.equals(new HashSet<>(files(tree))),
                "Android index extent");
    }

    static void dexFiles(Path dir, Set<Path> expected) throws Exception {
        int count = files(dir).size();

        require(count > 0, "Missing dex");

        for (int i = 1; i <= count; i++) {
            Path dex = dir.resolve(i == 1 ? "classes.dex" : "classes" + i + ".dex");
            require(Files.size(dex) >= 112 && Files.size(dex) < 128L << 20, "Dex length");
            byte[] bytes = Files.readAllBytes(dex);
            var header = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
            var checksum = new Adler32();
            checksum.update(bytes, 12, bytes.length - 12);
            require(
                    header.getInt(0) == 0x0a786564
                            && bytes[7] == 0
                            && header.getInt(32) == bytes.length
                            && header.getInt(8) == (int) checksum.getValue()
                            && header.getInt(96) > 0,
                    "Invalid dex");
            expected.add(dex);
        }
    }
}

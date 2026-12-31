import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

// Installed separately in a credential-free sandbox. The only wire input is a request and files.
@SuppressWarnings("DefaultPackage")
final class AssetWorker extends AssetProtocol {
    static final Path INPUTS = HERE.resolve("inputs");
    final Path root, work;
    final boolean mac, repeat;
    final String sha;
    final Kind k;

    AssetWorker(Path root, String sha, String id, String key, boolean repeat, boolean mac)
            throws Exception {
        this.root = root;
        this.sha = sha;
        this.repeat = repeat;
        this.mac = mac;
        work = root.resolve(".local/work").resolve(id);
        k = kind(root, new AssetPins(root), id);
        require(k.key().equals(key), "Wrong worker key");
    }

    String execute(String... args) throws Exception {
        var p = command(root, args);
        var env = p.environment();

        env.clear();
        env.put("JAVA_HOME", System.getProperty("java.home"));
        env.putAll(
                Map.of(
                        "HOME",
                        work.resolve("home").toString(),
                        "TMPDIR",
                        work.resolve("tmp").toString(),
                        "PATH",
                        System.getenv("PATH"),
                        "GIT_CONFIG_NOSYSTEM",
                        "1",
                        "GIT_CONFIG_GLOBAL",
                        "/dev/null",
                        "ZIG_GLOBAL_CACHE_DIR",
                        work.resolve("global").toString(),
                        "ZIG_LOCAL_CACHE_DIR",
                        work.resolve("local").toString(),
                        "CMAKE_BUILD_PARALLEL_LEVEL",
                        "2",
                        "LC_ALL",
                        "C",
                        "COPYFILE_DISABLE",
                        "1"));

        if (mac) {
            env.put("DEVELOPER_DIR", "/Library/Developer/CommandLineTools");
        }

        if (repeat && k.id().equals("e2fs-helpers")) {
            env.putAll(
                    Map.of(
                            "CPPFLAGS",
                            "-include /voyemu-ambient-header-must-not-exist.h",
                            "LDFLAGS",
                            "-Wl,--voyemu-ambient-linker-must-not-exist",
                            "PKG_CONFIG_PATH",
                            "/missing",
                            "PKG_CONFIG_LIBDIR",
                            "/missing"));
        }

        return run(p);
    }

    // The sandbox supplies individual read-only directory mounts in a fresh job root.
    // Never link an SDK, a downloads directory or an existing checkout into a build.
    static void binding(Path path) throws Exception {
        require(
                path.toRealPath().equals(path)
                        && Files.isDirectory(path)
                        && !Files.isWritable(path),
                "Expected read-only input: " + path.getFileName());
    }

    static void verifyInputs(Path root, Path manifest, String expected) throws Exception {
        require(digest(manifest).equals(expected), "Input manifest changed");
        var checked = new HashSet<Path>();

        for (String line : Files.readAllLines(manifest)) {
            require(line.length() > 66 && line.substring(64, 66).equals("  "), "Manifest syntax");
            String file = line.substring(66);
            require(
                    file.startsWith(".local/toolchains/")
                            || file.startsWith(".local/work/java-runtime/downloads/")
                            || file.startsWith(".local/work/kernel/base/"),
                    "Unapproved input location");
            Path f = child(root.resolve(".local"), file.substring(7));
            require(
                    f.toRealPath().equals(f)
                            && checked.add(f)
                            && !Files.isWritable(f)
                            && digest(f).equals(valid(line.substring(0, 64), HASH)),
                    "Unverified mounted input: " + f.getFileName());
        }

        require(!checked.isEmpty(), "Empty input manifest");
    }

    void unpackSecondary(Object meta) throws Exception {
        Path cache = Path.of("/cache");

        binding(cache);
        var args =
                new ArrayList<>(
                        List.of(
                                "cmake",
                                "-DMODE=install",
                                "-DSET_NAME=" + k.set(),
                                "-DFIXTURE_INPUTS=true",
                                "-P",
                                "src/dev/ci/toolchain-pins.cmake",
                                "--"));

        try (var profiles = Files.list(root.resolve("profiles"))) {
            for (Path p : profiles.sorted().toList()) {
                Path profile = p.resolve("profile.json");

                if (Files.isRegularFile(profile)) {
                    args.add(root.relativize(profile).toString());
                }
            }
        }

        var found = new HashSet<String>();

        for (String line : execute(args.toArray(String[]::new)).lines().toList()) {
            String[] row = line.split("\t", -1);

            if (!List.of("fixture-ndk", "kernel-ndk", "kernel-base", "kernel-source")
                    .contains(row[0])) {
                continue;
            }

            require(found.add(row[0]), "Duplicate secondary input");

            if (row[0].equals("kernel-source")) {
                require(
                        row[3].startsWith(".local/toolchains/downloads/sources/"),
                        "Kernel location");
                Path archive = child(root.resolve(".local"), row[3].substring(7));
                require(
                        digest(archive).equals(text(meta, "linux", k.id(), "sourceArchive")),
                        "Gitiles archive");
                continue;
            }

            String pin = valid(row[2], HASH);
            Path archive = child(cache, text(meta, "linux", k.id(), row[0]));
            require(
                    archive.toRealPath().equals(archive) && digest(archive).equals(pin),
                    "SDK archive pin");

            if (row[0].equals("kernel-base")) {
                Path base = Files.createDirectories(root.resolve(".local/work/kernel/base"));
                execute(
                        "unzip",
                        "-jq",
                        archive.toString(),
                        "*/kernel-ranchu",
                        "*/ramdisk.img",
                        "-d",
                        base.toString());

                for (String n : List.of("kernel-ranchu", "ramdisk.img")) {
                    regular(base.resolve(n));
                }
            } else {
                require(
                        row[3].equals(".local/toolchains/native-sdk/ndk/29.0.14206865"),
                        "Wrong NDK destination");
                Path dest = root.resolve(row[3]);
                Files.createDirectories(dest.getParent());
                Path tmp = Files.createDirectory(work.resolve("ndk"));
                execute("unzip", "-q", archive.toString(), "-d", tmp.toString());
                Files.move(tmp.resolve("android-ndk-r29"), dest);
                require(
                        Files.readString(dest.resolve("source.properties"))
                                .contains("Pkg.Revision = 29.0.14206865"),
                        "NDK version");
                String clang =
                        execute(
                                        dest.resolve(
                                                        "toolchains/llvm/prebuilt/linux-x86_64/bin/clang")
                                                .toString(),
                                        "--version")
                                .lines()
                                .findFirst()
                                .orElseThrow();
                require(clang.equals(text(meta, "linux", k.id(), "ndkClang")), "NDK compiler");
            }
        }

        require(
                found.equals(
                        k.id().equals("android-native")
                                ? java.util.Set.of("fixture-ndk")
                                : k.id().equals("kernel-qinggan-09")
                                        ? java.util.Set.of("kernel-ndk", "kernel-source")
                                        : java.util.Set.of(
                                                "kernel-ndk", "kernel-source", "kernel-base")),
                "Missing SDK input");
    }

    void prepare() throws Exception {
        for (String n : List.of("home", "tmp")) {
            Files.createDirectories(work.resolve(n));
        }

        require(
                execute("cmake", "--version").startsWith("cmake version 3.31.10\n")
                        && execute("ninja", "--version").equals("1.13.1")
                        && execute("zig", "version").equals("0.15.2"),
                "Worker version");
        resources();
        inputs();
    }

    void resources() throws Exception {
        int jobs = mac ? 3 : 2;
        var os =
                (com.sun.management.OperatingSystemMXBean)
                        java.lang.management.ManagementFactory.getOperatingSystemMXBean();
        long ram = os.getFreeMemorySize();

        if (!mac) {
            for (String line : Files.readAllLines(Path.of("/proc/meminfo"))) {
                if (line.startsWith("MemAvailable:")) {
                    ram = Long.parseLong(line.split("\\s+")[1]) * 1024;
                }
            }
        }

        long required =
                Long.parseLong(Files.readString(INPUTS.resolve("budget-" + k.id())).strip());
        require(
                required > 0
                        && Files.getFileStore(root).getUsableSpace() > required
                        && ram >= jobs * (1536L << 20)
                        && os.getAvailableProcessors() >= 2 * jobs,
                "Worker resource budget");
    }

    void inputs() throws Exception {
        String host = mac ? "macos" : "linux";
        var inventory = INPUTS.resolve("inventory.json");

        require(
                digest(inventory).equals(Files.readString(INPUTS.resolve("id")).strip()),
                "Inventory mismatch");
        Object meta = AssetPins.read(inventory);
        String manifest = text(meta, host, k.id(), "manifest");
        require(
                text(meta, host, k.id(), "key").equals(k.key()),
                "Inputs not reviewed for this key");
        verifyInputs(root, INPUTS.resolve(valid(manifest, HASH)), manifest);
        Path tools = root.resolve(".local/toolchains");
        binding(tools.resolve("downloads/sources"));

        if (!mac) {
            binding(tools.resolve("jdk-25.0.5+8"));
            require(execute("7zz", "i").contains("26.06"), "7-Zip version");
        }

        if (k.host()) {
            binding(tools.resolve("downloads/qnx-host"));
        }

        if (k.id().equals("java-runtime")) {
            binding(work.resolve("downloads"));
        }

        if (k.id().equals("android-native") || k.id().startsWith("kernel-")) {
            unpackSecondary(meta);
        }

        if (k.id().startsWith("kernel-")) {
            execute("bash", "src/dev/ci/toolchains-cache-key.test.sh");
            String suffix =
                    execute("bash", "src/dev/ci/toolchains.sh", "--cache-key-suffix", k.id());
            require(
                    suffix.equals(Files.readString(INPUTS.resolve("suffix-" + k.id())).strip()),
                    "Kernel input mismatch");
        }
    }

    String runner() throws Exception {
        String host = mac ? "macos-arm64" : "linux-x64";
        var build = work.resolve("runner");

        execute(
                "cmake",
                "-S",
                "src/app",
                "-B",
                build.toString(),
                "-G",
                "Ninja",
                "-DCMAKE_TOOLCHAIN_FILE=" + root + "/src/dev/toolchains/zig-" + host + ".cmake",
                "-DBUILD_TESTING=ON",
                "-DVOYEMU_BUILD_GRAPHICS=OFF");
        execute(
                "cmake",
                "--build",
                build.toString(),
                "--target",
                "qnx_host_test",
                "--parallel",
                "2");

        return build.resolve("qnx_host_test").toString();
    }

    void nativeEngine(Path payload) throws Exception {
        String host = k.id().substring(9);
        var tree = payload.resolve("tree");
        var source = Files.createDirectories(work.resolve("export"));
        var tar = work.resolve("source.tar");

        execute("git", "archive", "-o", tar.toString(), sha);
        execute("tar", "-xf", tar.toString(), "-C", source.toString());
        Path cache = source.resolve(".local/toolchains/downloads/qnx-host");
        binding(cache);
        String test = runner();
        Path built = source.resolve(".local/work/qnx-host-payload");
        execute(
                "cmake",
                "-DHOST=" + host,
                "-DOUTPUT=" + built,
                "-DNINJA=" + execute("which", "ninja"),
                "-P",
                source.resolve("src/dev/qnx/qnx-host-build.cmake").toString());
        execute(test, "--package", host, built.toString(), tree.toString());
        Files.writeString(payload.resolve("runner.txt"), execute("uname", "-srm"));
        var tools =
                List.of(
                        execute("/usr/bin/python3", "--version"),
                        (mac
                                        ? execute("xcrun", "clang", "--version")
                                        : execute("/usr/bin/make", "--version"))
                                .lines()
                                .findFirst()
                                .orElseThrow());
        Files.writeString(payload.resolve("tools.json"), AssetPins.compact(tools));
    }

    void pack(Path payload, Path output) throws Exception {
        String host = k.id().substring(9);

        if (k.id().equals(WINDOWS)) {
            Path archive = payload.resolve("native.zip");
            manifest(payload, java.util.Set.of("native.zip"));
            payload = work.resolve("hosted");
            unzip(archive, payload);
            require(
                    files(payload).size() == files(payload.resolve("tree")).size() + 1,
                    "Unexpected hosted files");
            AssetHost.windows(
                    AssetPins.read(INPUTS.resolve("inventory.json")),
                    Files.readString(payload.resolve("runner.txt")).strip());
        }

        var tree = payload.resolve("tree");

        if (k.id().equals(WINDOWS)) {
            execute("cmake", "-DMODE=windows-engine", "-P", "src/dev/ci/qnx-host-json.cmake");
            WindowsNative.windowsTree(root, tree);
        }

        String asset = k.id() + ".zip";
        Path zip = output.resolve(asset);
        execute("cmake", "-DINPUT=" + tree, "-DOUTPUT=" + zip, "-P", "src/dev/package/zip.cmake");

        if (!k.id().equals(WINDOWS)) {
            execute(runner(), "--check-asset", host, zip.toString());
        }

        var facts = new LinkedHashMap<String, Object>();
        facts.put("schema", new AssetPins.Literal("1"));
        facts.put("commit", sha);
        facts.put("runner", Files.readString(payload.resolve("runner.txt")).strip());
        facts.put(
                "tools",
                k.id().equals(WINDOWS) ? List.of() : AssetPins.read(payload.resolve("tools.json")));
        AssetHost.provenance(AssetPins.read(INPUTS.resolve("inventory.json")), k.id(), facts);
        facts.put("asset", asset);
        facts.put("sha256", digest(zip));
        Files.writeString(output.resolve("build.json"), AssetPins.compact(facts) + "\n");
        sources(output, sha);
    }

    void sources(Path output, String source) throws Exception {
        String host = k.id().substring(9);

        execute("bash", "src/dev/ci/qnx-host-sources.test.sh");
        execute(
                "bash",
                "src/dev/ci/qnx-host-sources.sh",
                host,
                source,
                output.toString(),
                root.resolve(".local/toolchains/downloads/qnx-host").toString());
        String base = k.id() + "-sources";
        var tar = output.resolve(base + ".tar");
        require(
                Files.readString(output.resolve(base + ".tar.sha256"))
                        .equals(digest(tar) + "  " + base + ".tar\n"),
                "Source checksum");
        // Only extract the archive just produced by the pinned recipe, never the incoming tree.
        execute("tar", "-xf", tar.toString(), "-C", work.toString());
        Path src = work.resolve(base);
        require(Files.readString(src.resolve("COMMIT")).strip().equals(source), "Wrong COMMIT");
        run(src, "sha256sum", "-c", "SHA256SUMS");
        var paths =
                new ArrayList<>(
                        List.of(
                                "git",
                                "-c",
                                "tar.umask=0022",
                                "archive",
                                "--prefix=voyemu/",
                                "-o",
                                work.resolve("expected.tar").toString(),
                                source,
                                "--"));

        var entries = git(root, "ls-tree", "--name-only", source).lines().toList();

        for (String p : List.of("src", "config", ".github", "CMakeLists.txt", "LICENSE")) {
            if (entries.contains(p)) {
                paths.add(p);
            }
        }

        execute(paths.toArray(String[]::new));
        require(
                Files.mismatch(work.resolve("expected.tar"), src.resolve("voyemu.tar")) == -1,
                "Source snapshot");

        for (String row : Files.readAllLines(src.resolve("SOURCES.tsv"))) {
            String[] parts = row.split("\t");
            String d = valid(parts[1], HASH);
            require(
                    d.equals(
                            digest(
                                    src.resolve("inputs")
                                            .resolve(
                                                    d
                                                            + "-"
                                                            + name(
                                                                    parts[2].substring(
                                                                            parts[2].lastIndexOf(
                                                                                            '/')
                                                                                    + 1))))),
                    "Upstream bytes");
        }
    }

    Path build(Path payload) throws Exception {
        Path output = work.resolve("asset");

        if (k.host()) {
            if (mac || k.id().equals(LINUX)) {
                nativeEngine(payload);
            }

            if (mac) {
                return payload;
            }

            pack(payload, Files.createDirectory(output));
        } else {
            execute(
                    "cmake",
                    "-DKIND=" + k.id(),
                    "-DOUTPUT=" + output,
                    "-DPARALLEL=2",
                    "-P",
                    "src/dev/ci/asset-build.cmake");

            if (k.id().equals("e2fs-helpers")) {
                execute(
                        "bash",
                        "src/app/prepare/api30_root_layout_helper.test.sh",
                        output + "/api30-root-layout-linux-x64",
                        "/sbin/mke2fs",
                        "/sbin/debugfs",
                        work + "/api30");
                execute(
                        "bash",
                        "src/app/prepare/offline_system_helper.test.sh",
                        output + "/offline-system-linux-x64",
                        "/sbin/mke2fs",
                        "/sbin/debugfs",
                        "/sbin/e2fsck",
                        work + "/offline");
            }
        }

        manifest(output, k.files());
        clean(root, sha);

        return install(output, false);
    }

    Path install(Path output, boolean replay) throws Exception {
        AssetContents.check(root, k.id(), output, work);

        if (k.id().equals("uncrustify")) {
            Object config =
                    field(
                            AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)),
                            "developerTools",
                            "uncrustify");
            String tool =
                    output.resolve(
                                    name(
                                            Path.of(text(config, "binaries", "linux-x64", "url"))
                                                    .getFileName()
                                                    .toString()))
                            .toString();
            require(
                    execute(tool, "--version")
                            .equals("Uncrustify-" + text(config, "version") + "_f"),
                    "Formatter version");
            execute(
                    tool,
                    "-q",
                    "-c",
                    "config/config-uncrustify.cfg",
                    "-l",
                    "CPP",
                    "-f",
                    "src/app/core/asset_candidate.test.cpp",
                    "-o",
                    work.resolve("formatted.cpp").toString());
        }

        if (k.id().startsWith("kernel-")) {
            kernel(output);
        }

        var pins = new AssetPins(root);

        if (!replay) {
            pins.write(k.id(), output, k.tag());
        }

        require(
                pins.differing(k.id(), output).isEmpty() && k.key().equals(pins.key(k.id())),
                "Candidate drift");
        Files.writeString(
                work.resolve("selected.json"),
                AssetPins.compact(
                        pins.pins(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), k.id())));
        execute(
                "cmake",
                "-DKIND=" + k.id(),
                "-DINPUT=" + output,
                "-DPARALLEL=2",
                "-P",
                "src/dev/ci/asset-install.cmake");

        if (k.id().equals("java-runtime")) {
            Object runtime =
                    field(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), "javaRuntime");
            String runtimeSha = valid(text(runtime, "assets", "linux-x64", "sha256"), HASH);
            Path java =
                    root.resolve(".local/toolchains/java-runtime-" + runtimeSha)
                            .resolve("bin/java");
            var modules = new HashSet<String>();

            for (String line : execute(java.toString(), "--list-modules").lines().toList()) {
                String[] parts = line.split("@");
                require(
                        parts.length == 2 && text(runtime, "version").startsWith(parts[1] + "+"),
                        "Runtime version");
                modules.add(parts[0]);
            }

            require(
                    modules.equals(new HashSet<>((List<?>) field(runtime, "modules"))),
                    "Runtime modules");
        }

        return output;
    }

    static void kernel(Path dir) throws Exception {
        var descriptor = AssetPins.read(dir.resolve("development-kernel.json"));
        var facts = AssetPins.read(dir.resolve("build.json"));

        require(
                text(facts, "schema").equals("1")
                        && text(facts, "runtime_accepted").equals("false")
                        && text(facts, "stage").equals("built-not-runtime-accepted")
                        && field(facts, "descriptor").equals(descriptor)
                        && text(descriptor, "sha256").equals(digest(dir.resolve("Image"))),
                "Kernel provenance");
    }

    Path returned(Path request, String source) throws Exception {
        require(!mac, "Wrong installation host");
        Path files = request.resolve("download"), pins = root.resolve(AssetPins.TOOLCHAIN);

        Files.copy(
                request.resolve("pins.json"),
                pins,
                java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        String identity = digest(pins);
        var tool = new AssetPins(root);
        require(tool.key(k.id()).equals(k.key()), "Wrong replay inputs");
        var selected = kind(root, tool, k.id());
        var hashes = TrustedAssets.downloaded(selected, files, INPUTS.resolve("inventory.json"));
        Path output = Files.createDirectory(work.resolve("asset"));

        for (String file : k.files()) {
            Path local = Files.createLink(output.resolve(file), files.resolve(file));

            if (k.id().equals("uncrustify") || k.id().equals("e2fs-helpers")) {
                require(local.toFile().setExecutable(true, true), "Executable mode");
            }
        }

        require(tool.differing(k.id(), output).isEmpty(), "Wrong public pins");

        if (k.host()) {
            if (!source.equals(sha)) {
                run(
                        command(root, "git", "index-pack", "--stdin")
                                .redirectInput(request.resolve("archive.pack").toFile()));
            }

            Path regenerated = Files.createDirectory(work.resolve("sources"));
            sources(regenerated, source);

            for (String suffix : List.of(".tar", ".tar.sha256")) {
                String name = k.id() + "-sources" + suffix;
                require(
                        Files.mismatch(regenerated.resolve(name), output.resolve(name)) == -1,
                        "Source archive differs");
            }

            String zip = k.id() + ".zip";
            var facts = AssetPins.read(output.resolve("build.json"));
            require(
                    text(facts, "schema").equals("1")
                            && text(facts, "commit").equals(source)
                            && text(facts, "asset").equals(zip)
                            && text(facts, "sha256").equals(hashes.get(zip)),
                    "Wrong public provenance");

            var inventory = AssetPins.read(INPUTS.resolve("inventory.json"));

            if (selected.pinned().equals(selected.tag())) {
                AssetHost.provenance(inventory, k.id(), facts);
            } else {
                require(
                        text(inventory, "linux", k.id(), "historicalFacts")
                                .equals(digest(output.resolve("build.json"))),
                        "Unreviewed historical host");
            }

            if (k.id().equals(WINDOWS)) {
                Path extracted = work.resolve("windows");
                unzip(output.resolve(zip), extracted);
                WindowsNative.windowsTree(root, extracted);
            } else {
                execute(
                        runner(),
                        "--check-asset",
                        k.id().substring(9),
                        output.resolve(zip).toString());
            }
        }

        install(output, true);
        require(
                identity.equals(digest(pins))
                        && hashes.equals(
                                TrustedAssets.downloaded(
                                        selected, files, INPUTS.resolve("inventory.json"))),
                "Replay changed bytes");
        Path proof = Files.createDirectory(work.resolve("proof"));
        Files.writeString(proof.resolve("receipt"), receipt(selected, source, identity, hashes));

        return proof;
    }

    public static void main(String[] args) throws Exception {
        require(
                Runtime.version().equalsIgnoreOptional(Runtime.Version.parse("25.0.5+8"))
                        && System.getenv("SSH_AUTH_SOCK") == null,
                "Executor environment");
        boolean mac = System.getProperty("os.name").equals("Mac OS X");
        require(
                mac
                        ? System.getProperty("os.arch").equals("aarch64")
                        : System.getProperty("os.name").equals("Linux")
                                && System.getProperty("os.arch").equals("amd64"),
                "Wrong host");

        AssetHost.isolated(mac);
        AssetHost.match(
                AssetPins.read(INPUTS.resolve("inventory.json")),
                mac ? "macos" : "linux",
                AssetHost.facts(mac, false));
        serve(mac, AssetWorker::prepare);
    }

    interface Setup {
        void prepare(AssetWorker worker) throws Exception;
    }

    static void serve(boolean mac, Setup setup) throws Exception {
        try (var in = new DataInputStream(new BufferedInputStream(System.in));
                var out = new DataOutputStream(new BufferedOutputStream(System.out))) {
            String sha = valid(in.readUTF(), SHA),
                    id = name(in.readUTF()),
                    key = valid(in.readUTF(), HASH);
            boolean repeat = in.readBoolean();
            require(
                    (!mac || id.equals(MAC))
                            && valid(in.readUTF(), HASH)
                                    .equals(Files.readString(INPUTS.resolve("id")).strip()),
                    "Wrong inputs");
            String operation = valid(in.readUTF(), mac || repeat ? "build" : "build|" + SHA);
            Path dir = Files.createDirectory(HERE.resolve("exchange")),
                    root = HERE.resolve(repeat ? "repeat/deep/root" : "a"),
                    payload = Files.createDirectory(dir.resolve("payload"));
            require(
                    root.toRealPath().equals(root) && !Files.exists(root.resolve(".git")),
                    "Fresh root required");

            try (var list = Files.list(root)) {
                require(
                        list.toList().equals(List.of(root.resolve(".local"))),
                        "Unexpected workspace");
            }

            receive(in, dir.resolve("request"));
            require(in.read() == -1, "Trailing request");
            git(root, "init", "--template=", "-q");
            Files.writeString(root.resolve(".git/shallow"), sha + "\n");
            run(
                    command(root, "git", "index-pack", "--stdin")
                            .redirectInput(dir.resolve("request/source.pack").toFile()));
            checkout(root, sha);
            var worker = new AssetWorker(root, sha, id, key, repeat, mac);
            setup.prepare(worker);

            if (!mac && (id.equals(MAC) || id.equals(WINDOWS))) {
                payload = dir.resolve("request/native");
            }

            Path result =
                    operation.equals("build")
                            ? worker.build(payload)
                            : worker.returned(dir.resolve("request"), operation);
            out.writeUTF(key);
            send(out, result);
        }
    }
}

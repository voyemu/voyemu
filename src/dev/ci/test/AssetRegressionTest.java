import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

@SuppressWarnings("DefaultPackage")
final class AssetRegressionTest extends AssetProtocol {
    static Path dir(Path base) throws Exception {
        return Files.createTempDirectory(base, "attempt-");
    }

    // Only transport and host setup are local fixtures. Run production framing, checkout,
    // build, pin generation, native offline installer, public replay and receipt verification.
    public static void main(String[] args) throws Exception {
        if (args.length == 1 && args[0].equals("mac")) {
            try {
                AssetWorker.main(new String[0]);
                throw new AssertionError("Expected empty request");
            } catch (java.io.EOFException expected) {
                require(!Files.exists(HERE.resolve("exchange")), "Late EOF");
                System.err.println(
                        "Mac worker: isolated, all host facts matched, awaiting request");

                return;
            }
        }

        AssetWorker.serve(
                false,
                w -> {
                    Files.createDirectories(w.work.resolve("home"));
                    Files.createDirectories(w.work.resolve("tmp"));
                });
    }

    static void wire(Path state, Path repo, String base, Kind kernel, Path installer)
            throws Exception {
        Path root = TrustedAssets.snapshot(dir(state), repo, base);
        Path ci = root.resolve("src/dev/ci");
        var pin =
                new AssetPins(root)
                        .pins(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), kernel.id())
                        .getFirst();

        pin.remove("url");
        pin.put("sha256", hash("synthetic kernel"));
        String descriptor = AssetPins.compact(pin);
        String build =
                AssetPins.compact(
                        Map.of(
                                "schema",
                                "1",
                                "runtime_accepted",
                                "false",
                                "stage",
                                "built-not-runtime-accepted",
                                "descriptor",
                                pin));
        Files.writeString(
                ci.resolve("asset-build.cmake"),
                """
                file(MAKE_DIRECTORY "${OUTPUT}")
                file(WRITE "${OUTPUT}/Image" "synthetic kernel")
                file(WRITE "${OUTPUT}/development-kernel.json" [==[%s]==])
                file(WRITE "${OUTPUT}/build.json" [==[%s]==])
                """
                        .formatted(descriptor, build));
        Files.writeString(
                ci.resolve("asset-install.cmake"),
                """
                execute_process(COMMAND [==[%s]==] "${CMAKE_CURRENT_BINARY_DIR}" "${KIND}" "${INPUT}" COMMAND_ERROR_IS_FATAL ANY)
                """
                        .formatted(installer));
        git(root, "add", "src/dev/ci");
        String source = TrustedAssetsTest.fixtureCommit(root, "-p", base);
        checkout(root, source);
        var client =
                new TrustedAssets(state, dir(state), root, source, true, hash("inventory")) {
                    int calls;
                    Kind selected;
                    Path payload;
                    Remote published;

                    @Override
                    Target lookup(String tag) {
                        return new Target(
                                source,
                                Map.of(
                                        "name",
                                        tag,
                                        "body",
                                        notes(selected, source),
                                        "draft",
                                        "false"));
                    }

                    @Override
                    Remote download(String tag, Target target, boolean fetch, Path dest)
                            throws Exception {
                        if (dest != null) {
                            for (Path p : files(payload)) {
                                Files.copy(p, dest.resolve(p.getFileName()));
                            }
                        }

                        return published;
                    }

                    @Override
                    Process connect(Kind k, boolean repeat, boolean mac) throws Exception {
                        require(!mac, "Unexpected Mac request");
                        calls++;
                        Path job = dir(state);
                        Files.createDirectory(job.resolve("inputs"));
                        Files.writeString(job.resolve("inputs/id"), inputs);
                        Files.createDirectories(
                                job.resolve(repeat ? "repeat/deep/root/.local" : "a/.local"));

                        return command(
                                        job,
                                        System.getProperty("java.home") + "/bin/java",
                                        "-cp",
                                        Path.of(System.getProperty("java.class.path"))
                                                .toRealPath()
                                                .toString(),
                                        "AssetRegressionTest")
                                .start();
                    }
                };
        var k = kind(root, client.pins, kernel.id());
        Path a = client.copy(k, false, null), b = client.copy(k, true, null);
        compare(k, a, b);
        client.pins.write(k.id(), a, k.tag());
        var after = kind(root, client.pins, k.id());
        var oldManifest = manifest(a, k.files());
        var historical =
                new TrustedAssets.Remote(k.pinned(), source, "1", false, oldManifest, oldManifest);
        client.pins.write(k.id(), a, k.pinned());
        var old = kind(root, client.pins, k.id());
        require(TrustedAssets.legacy(old), "Expected historical kernel");
        client.baseline(old, historical);
        client.replay(old, a, historical);
        TrustedAssetsTest.reject(() -> client.seal(old, a, oldManifest));
        TrustedAssetsTest.reject(() -> TrustedAssets.expected(after, a));
        client.pins.write(k.id(), a, k.tag());
        Files.writeString(a.resolve(SUMS), sums(oldManifest));
        var hashes = TrustedAssets.expected(after, a);
        var release = new TrustedAssets.Remote(k.tag(), source, "2", false, hashes, hashes);
        client.replay(after, a, release);
        client.shadow = true;
        client.selected = after;
        client.payload = a;
        client.published = release;
        client.builds.put(k.id(), source);
        client.known.put(k.id(), release);
        client.remember(after);
        client.preflight(after);
        client.build(after);
        client.audit(List.of(after));
        require(client.hits.contains(k.id()) && client.calls == 4, "Cache hit contacted worker");
        Files.writeString(a.resolve("Image"), "changed");
        TrustedAssetsTest.reject(() -> client.audit(List.of(after)));
        require(client.calls == 4, "Bad download reached worker");

        System.out.println(
                "Wire: real exchange/serve A+B and historical/current public replay, synthetic"
                        + " kernel, native installer");
    }

    static void windowsTools(Path state) throws Exception {
        Path root = dir(state),
                ci = Files.createDirectories(root.resolve("src/dev/ci")),
                tools = Files.createDirectories(root.resolve(".local/toolchains"));

        Files.createDirectories(root.resolve("src/app"));
        Files.copy(
                HERE.resolve("src/dev/ci/windows-tools.cmake"), ci.resolve("windows-tools.cmake"));
        Path scripts = Files.createDirectories(root.resolve("src/dev/toolchains"));

        for (String script : List.of("install.cmake", "download.cmake")) {
            Files.copy(HERE.resolve("src/dev/toolchains/" + script), scripts.resolve(script));
        }

        var pins = new TreeMap<String, Object>();

        for (String n : List.of("zig", "jdk", "cmake", "ninja", "ccache")) {
            String directory = ".local/toolchains/" + (n.equals("zig") ? "zig-0.15.2" : n);
            Path archive = root.resolve(n + ".zip");

            try (var z = new ZipOutputStream(Files.newOutputStream(archive))) {
                z.putNextEntry(new ZipEntry("wrap/" + n + ".exe"));
                z.write(n.getBytes(java.nio.charset.StandardCharsets.UTF_8));

                if (n.equals("ninja") || n.equals("ccache")) {
                    // Exercise flattening and the host executable on POSIX test runners.
                    z.putNextEntry(new ZipEntry("wrap/bin/" + n));
                    z.write(1);
                    z.putNextEntry(new ZipEntry("wrap/doc/license"));
                    z.write(2);
                }
            }

            pins.put(
                    n,
                    Map.of(
                            "directory", directory,
                            "url", archive.toUri().toASCIIString(),
                            "sha256", digest(archive)));
        }

        Files.writeString(
                root.resolve(AssetPins.TOOLCHAIN),
                AssetPins.compact(
                        Map.of(
                                "developerTools",
                                Map.of(
                                        "windowsBuild",
                                        pins,
                                        "macosBuild",
                                        pins,
                                        "linuxBuild",
                                        pins))));
        run(root, "cmake", "-DTOOLS=build", "-P", "src/dev/toolchains/install.cmake");
        run(root, "cmake", "-P", "src/dev/ci/windows-tools.cmake");
        Path zig = tools.resolve("zig-0.15.2");
        Path record = tools.resolve("install-zig-" + digest(root.resolve("zig.zip")) + ".sha256");

        Path archive = tools.resolve("archive-" + digest(root.resolve("zig.zip")) + ".blob");

        for (Path file : List.of(archive, zig.resolve("zig.exe"), tools.resolve("ccache/license"))) {
            Files.move(root.resolve(".local/work"), dir(root).resolve("checked"));
            Path alias = Files.createLink(root.resolve("second-name"), file);
            TrustedAssetsTest.reject(
                    () -> run(root, "cmake", "-P", "src/dev/ci/windows-tools.cmake"));
            Files.delete(alias);
            Files.createDirectories(root.resolve(".local/work"));
        }

        for (Path file :
                List.of(
                        zig.resolve("zig.exe"),
                        zig.resolve(".voyemu-install"),
                        record,
                        tools.resolve("ccache/license"))) {
            Files.move(root.resolve(".local/work"), dir(root).resolve("checked"));
            byte[] original = Files.readAllBytes(file);
            Files.writeString(file, "changed");
            TrustedAssetsTest.reject(
                    () -> run(root, "cmake", "-P", "src/dev/ci/windows-tools.cmake"));
            Files.write(file, original);
        }

        Files.move(root.resolve(".local/work"), dir(root).resolve("checked"));
        Files.writeString(zig.resolve("extra"), "extra");
        TrustedAssetsTest.reject(() -> run(root, "cmake", "-P", "src/dev/ci/windows-tools.cmake"));
    }

    static void runs(Path state, String source) throws Exception {
        var registry =
                new AssetRegistry(state, dir(state), HERE, source) {
                    int scans;
                    String status = "completed";
                    boolean race;

                    @Override
                    Object get(String url) {
                        if (url.endsWith("assets.yml")) {
                            return Map.of("id", "3");
                        }

                        require(
                                url.contains("/runs?per_page=100&page=")
                                        && !url.contains("status="),
                                "Filtered scan");
                        boolean first = url.endsWith("=1");

                        if (first) {
                            scans++;
                        }

                        var rows = new ArrayList<Object>();

                        for (int i = first ? 1 : 101; i <= (first ? 100 : 101); i++) {
                            rows.add(
                                    Map.of(
                                            "id",
                                            Integer.toString(i),
                                            "workflow_id",
                                            "3",
                                            "head_sha",
                                            source,
                                            "head_branch",
                                            "other",
                                            "run_attempt",
                                            race && scans > 1 && i == 1 ? "2" : "1",
                                            "status",
                                            i == 101 ? status : "completed",
                                            "conclusion",
                                            "success"));
                        }

                        return Map.of("total_count", "101", "workflow_runs", rows);
                    }
                };

        registry.stableRuns();

        for (String status : List.of("requested", "in_progress", "pending", "unknown")) {
            registry.status = status;
            TrustedAssetsTest.reject(registry::stableRuns);
        }

        registry.status = "completed";
        registry.scans = 0;
        registry.race = true;
        TrustedAssetsTest.reject(registry::stableRuns);
    }

    static void draft(Path state, Path root, String sha, Kind kind) throws Exception {
        Path files = dir(state);

        for (String name : kind.files()) {
            Files.writeString(files.resolve(name), name);
        }

        Files.writeString(files.resolve(SUMS), sums(manifest(files, kind.files())));
        var original = TrustedAssets.expected(kind, files);
        var writer = new TrustedAssetsTest(state, root, sha);
        writer.stop = 4;
        TrustedAssetsTest.reject(() -> writer.publish(kind, files, original));
        require(writer.uploads == 1, "Expected one upload");
        String last = "offline-system-win32-x64";
        Files.writeString(files.resolve(last), "substituted");
        TrustedAssetsTest.reject(() -> writer.publish(kind, files, original));
        var swapped = new TreeMap<>(original);
        swapped.remove(SUMS);
        swapped.put(last, digest(files.resolve(last)));
        Files.writeString(files.resolve(SUMS), sums(swapped));
        TrustedAssetsTest.reject(
                () -> writer.publish(kind, files, TrustedAssets.expected(kind, files)));
        Files.writeString(files.resolve(last), last);
        swapped.put(last, digest(files.resolve(last)));
        Files.writeString(files.resolve(SUMS), sums(swapped));
        writer.assets.put(last, "89");
        writer.bytes.put(last, original.get(last));
        TrustedAssetsTest.reject(() -> writer.publish(kind, files, original));
        require(writer.uploads == 1, "Later unconfirmed item missed before upload");
        writer.assets.remove(last);
        writer.bytes.remove(last);
        writer.publish(kind, files, original);
        require(writer.uploads == original.size(), "Failed exact draft recovery");
    }

    static void shadow(Path state, String sha, Kind windows) throws Exception {
        var c =
                new TrustedAssets(state, dir(state), HERE, sha, true, hash("shadow")) {
                    @Override
                    Object change(String method, String url, Map<String, ?> body) {
                        throw new AssertionError("Shadow dispatch");
                    }

                    @Override
                    List<Path> windows(Kind k) {
                        throw new AssertionError("Hosted request");
                    }
                };

        TrustedAssetsTest.reject(() -> c.build(windows));
        c.known.put(
                WINDOWS,
                new TrustedAssets.Remote(windows.pinned(), sha, "1", false, Map.of(), Map.of()));
        c.build(windows);
        require(c.builds.get(WINDOWS).equals(sha), "Shadow Windows verification");
    }

    static void mac(Path state) throws Exception {
        if (!System.getProperty("os.name").equals("Mac OS X")) {
            return;
        }

        Path job = dir(state), jdk = Path.of(System.getProperty("java.home")).toRealPath();
        Path policy = Files.createDirectory(job.resolve("inputs"));
        Path sibling = Files.writeString(state.resolve("sibling"), "private");

        Path probe =
                Files.writeString(
                        job.resolve("NetworkProbe.java"),
                        """
                        import java.net.*;
                        class NetworkProbe {
                            public static void main(String[] args) throws Exception {
                                try(var socket=new ServerSocket()) {
                                    socket.bind(new InetSocketAddress(InetAddress.getLoopbackAddress(),0));
                                    throw new AssertionError("Allowed loopback");
                                }catch(SocketException e){
                                    if(!e.getMessage().contains("permitted") && !e.getMessage().contains("denied")){throw e;}
                                }
                            }
                        }
                        """);

        Path classes = Files.createDirectory(policy.resolve("classes"));

        for (Path file : files(Path.of(System.getProperty("java.class.path")).toRealPath())) {
            if (file.toString().endsWith(".class")) {
                Files.copy(file, classes.resolve(file.getFileName()));
            }
        }

        var host = AssetHost.facts(true, false);
        host.put("git", run(job, "/usr/bin/git", "--version"));
        Files.writeString(
                policy.resolve("inventory.json"),
                AssetPins.compact(
                        Map.of("hosts", Map.of("macos", host, "publisher", Map.of("uid", "0")))));
        Files.createDirectory(job.resolve("home"));
        Path tmp = Files.createDirectory(job.resolve("tmp"));

        for (List<String> cmd :
                List.of(
                        List.of("/usr/bin/true"),
                        List.of(
                                jdk + "/bin/java",
                                "-Djava.io.tmpdir=" + tmp,
                                "-cp",
                                classes.toString(),
                                "AssetRegressionTest",
                                "mac"),
                        List.of(jdk + "/bin/java", "-version"),
                        List.of(jdk + "/bin/java", "-Djava.io.tmpdir=" + job, probe.toString()),
                        List.of(
                                "/bin/bash",
                                "-c",
                                "test ! -r \"$1\" && test ! -w \"$2\" && test ! -r /Users && test !"
                                        + " -r \"$3\" && test ! -r /Library && test ! -r"
                                        + " /Library/Developer",
                                "probe",
                                sibling.toString(),
                                policy.toString(),
                                state.toString()))) {
            var pb =
                    MacSandbox.sandbox(
                                    job,
                                    jdk,
                                    jdk,
                                    policy,
                                    jdk,
                                    jdk + "/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                                    cmd)
                            .redirectInput(Path.of("/dev/null").toFile());
            finish(pb.start(), "Mac policy " + cmd.getFirst());
        }
    }

    static final class History {
        String remote;
        int downloads, exchanges;
        final Map<String, Path> files = new TreeMap<>();
        final Map<String, TrustedAssets.Remote> releases = new TreeMap<>();
        final Map<String, Kind> kinds = new TreeMap<>();
        final Map<String, String> pins = new TreeMap<>();
    }

    // Git objects and the recovery code are real. GitHub and install receipts are fixtures.
    static final class Recovery extends TrustedAssets {
        final History history;

        Recovery(Path state, Path job, Path root, String sha, History history) throws Exception {
            super(state, job, root, sha, false, hash("inventory"));
            this.history = history;
            policyId = hash("policy");
        }

        @Override
        TrustedAssets fork(Path child, Path tree, String tip) throws Exception {
            var next = new Recovery(state, child, tree, tip, history);

            next.approved = approved;

            return next;
        }

        @Override
        String mainRef() {
            return history.remote;
        }

        @Override
        void authority(String expected) {
            require(expected.equals(history.remote), "Unexpected branch");
        }

        @Override
        void guard(String expected) {
            throw new AssertionError("Recovery attempted publication");
        }

        @Override
        Target lookup(String tag) {
            String b = history.releases.get(tag).commit();

            return new Target(b, Map.of("name", tag, "body", notes(history.kinds.get(tag), b)));
        }

        @Override
        void remotePins(String tip, Path tree) throws Exception {
            require(
                    digest(tree.resolve(AssetPins.TOOLCHAIN)).equals(history.pins.get(tip)),
                    "Pin bytes");
        }

        @Override
        Remote download(String tag, Target t, boolean fetch, Path dest) throws Exception {
            if (dest != null) {
                history.downloads++;

                for (Path p : files(history.files.get(tag))) {
                    Files.copy(p, dest.resolve(p.getFileName()));
                }
            }

            return history.releases.get(tag);
        }

        @Override
        Path exchange(Kind k, boolean repeat, boolean mac, Path directory, Remote release)
                throws Exception {
            history.exchanges++;
            Path response = dir(state);

            record(
                    response.resolve("receipt"),
                    receipt(
                            k,
                            release.commit(),
                            digest(root.resolve(AssetPins.TOOLCHAIN)),
                            release.hashes()));

            return response;
        }
    }

    static void chain(
            Path state, Path repo, String source, List<Kind> kinds, Map<String, Path> payloads)
            throws Exception {
        var h = new History();
        Path top = Files.createDirectory(state.resolve(source));
        String parent = source;
        Path prior = repo;
        String first = "";

        for (boolean windows : List.of(false, true)) {
            Path job = Files.createDirectories(state.resolve(parent));
            Path attempt = dir(job);
            Path root = TrustedAssets.snapshot(attempt, prior, parent);
            var client = new Recovery(state, job, root, parent, h);
            client.once(
                    "READY",
                    parent
                            + " "
                            + git(root, "rev-parse", "HEAD^{tree}")
                            + " "
                            + client.policyId
                            + " "
                            + client.inputs);

            if (windows) {
                client.once("parent", source);
            }

            for (Kind k : kinds) {
                if (k.id().equals(WINDOWS) != windows) {
                    if (windows) {
                        client.once(
                                "finished-" + k.id(),
                                source + "\n" + h.releases.get(k.tag()).receipt());
                    }

                    continue;
                }

                Path output = payloads.get(k.id());
                Path input = dir(state);

                for (String n : k.files()) {
                    Files.copy(output.resolve(n), input.resolve(n));
                }

                client.pins.write(k.id(), input, k.tag());
                var hashes = TrustedAssets.expected(k, output);
                var remote = new TrustedAssets.Remote(k.tag(), parent, "4", false, hashes, hashes);
                client.once("pin-proof-" + k.id(), parent + "\n" + remote.receipt());
                h.files.put(k.tag(), output);
                h.kinds.put(k.tag(), k);
                h.releases.put(k.tag(), remote);
            }

            git(root, "add", AssetPins.TOOLCHAIN);
            String tip = TrustedAssetsTest.fixtureCommit(root, "-p", parent);
            checkout(root, tip);
            h.pins.put(tip, digest(root.resolve(AssetPins.TOOLCHAIN)));
            client.once("pin-intent", tip);
            client.once("pin-confirmed", tip + " " + attempt.getFileName());

            if (!windows) {
                first = tip;
                client.once("pin", tip);
            }

            parent = tip;
            prior = root;
        }

        h.remote = parent;

        for (String requested : List.of(source, first)) {
            String original = TrustedAssets.origin(state, requested);
            require(original.equals(source), "Wrong recovery source");
            var c =
                    new Recovery(
                            state,
                            top,
                            TrustedAssets.snapshot(dir(top), repo, original),
                            original,
                            h);
            int before = h.downloads, exchanges = h.exchanges;
            c.start("resume", TrustedAssets.read(top.resolve("READY")), kinds);
            require(requested.equals(source) || exchanges == h.exchanges, "DONE contacted worker");
            require(
                    TrustedAssets.read(top.resolve("DONE")).equals(h.remote)
                            && h.downloads - before >= kinds.size(),
                    "Skipped chain verification");
        }

        var c = new Recovery(state, top, TrustedAssets.snapshot(dir(top), repo, source), source, h);
        var file =
                h.files
                        .get(kinds.getFirst().tag())
                        .resolve(kinds.getFirst().files().iterator().next());
        String bytes = Files.readString(file);
        Files.writeString(file, "foreign");
        TrustedAssetsTest.reject(() -> c.recoverPin(h.remote, kinds));
        Files.writeString(file, bytes);
        h.remote = "a".repeat(40);
        TrustedAssetsTest.reject(() -> c.recoverPin(h.remote, kinds));
        System.out.println(
                "Resume from S/P1 through P2 without checkout pins, rejected changed DONE and"
                        + " foreign head");
    }

    static void sidecars(Path state, String source, List<Kind> kinds) throws Exception {
        int count = 0;

        for (var original : kinds) {
            boolean kernel = original.id().equals("kernel-qinggan-11");

            if (!kernel && !original.id().equals("uncrustify")) {
                continue;
            }

            Path output = dir(state);
            var pins = new TreeMap<String, String>();

            for (String file : original.files()) {
                Files.writeString(output.resolve(file), file);

                if (original.pins().containsKey(file)) {
                    pins.put(file, hash(file));
                }
            }

            var k =
                    new Kind(
                            original.id(),
                            original.key(),
                            original.pinned(),
                            pins,
                            original.files(),
                            original.notes());

            if (!kernel) {
                Files.writeString(output.resolve(SUMS), sums(pins));
            }

            Path extra = Files.writeString(output.resolve("fixture-source.tar"), "source");
            Files.writeString(
                    output.resolve("fixture-source.tar.sha256"),
                    sums(Map.of("fixture-source.tar", digest(extra))));
            var extent = new TreeMap<String, String>();

            for (Path file : files(output)) {
                extent.put(file.getFileName().toString(), digest(file));
            }

            Path inventory = state.resolve("inventory.json");
            Files.writeString(
                    inventory, AssetPins.compact(Map.of("historical", Map.of(k.pinned(), extent))));
            var client =
                    new TrustedAssets(state, dir(state), HERE, source, true, digest(inventory));
            var remote = new TrustedAssets.Remote(k.pinned(), source, "1", false, extent, extent);
            client.baseline(k, remote);
            require(
                    TrustedAssets.downloaded(k, output, inventory).equals(extent),
                    "Historical download");
            TrustedAssetsTest.reject(() -> TrustedAssets.expected(k, output));

            for (String change : List.of("missing", "changed", "extra")) {
                var altered = new TreeMap<>(extent);

                switch (change) {
                    case "missing" -> altered.remove("fixture-source.tar");
                    case "changed" -> altered.put("fixture-source.tar", hash("other"));
                    default -> altered.put("extra.tar", hash("extra"));
                }

                TrustedAssetsTest.reject(() ->
                        client.baseline(
                                k,
                                new TrustedAssets.Remote(
                                        k.pinned(), source, "1", false, altered, altered)));
            }

            Files.writeString(extra, "changed");
            TrustedAssetsTest.reject(() -> TrustedAssets.downloaded(k, output, inventory));
            count++;
        }

        require(count == 2, "Historical fixture coverage");
        System.out.println(
                "Historical kernel and Uncrustify: exact synthetic source inventories,"
                        + " missing/changed/extra and new publication rejected");
    }

    static void contents(Path state) throws Exception {
        Path broken = dir(state).resolve("repacked.zip");

        try (var z = new ZipOutputStream(Files.newOutputStream(broken))) {
            z.putNextEntry(new ZipEntry("index.json"));
            z.write(
                    "{\"observer\":{\"sources\":{},\"api\":28}}"
                            .getBytes(java.nio.charset.StandardCharsets.UTF_8));
        }

        TrustedAssetsTest.reject(() -> AssetContents.android(HERE, broken, dir(state)));
        TrustedAssetsTest.reject(() -> AssetContents.helper(HERE, broken, dir(state)));
        var pins = field(AssetPins.read(HERE.resolve(AssetPins.TOOLCHAIN)), "javaRuntime");

        for (String host : List.of("linux-x64", "darwin-arm64", "win32-x64")) {
            Path tree = dir(state);
            Path image = Files.createDirectory(tree.resolve("java-runtime"));
            Files.writeString(
                    image.resolve("release"), "JAVA_VERSION=\"25.0.5\"\nMODULES=\"java.base\"\n");
            TrustedAssetsTest.reject(() -> AssetContents.runtime(pins, host, tree));
        }
    }
}

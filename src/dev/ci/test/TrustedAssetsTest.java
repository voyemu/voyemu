import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

// No commands to GitHub, SSH or an actual publisher. Real keys, pins and isolated Git objects.
@SuppressWarnings("DefaultPackage")
public final class TrustedAssetsTest extends TrustedAssets {
    int writes, guards, stop, uploads;
    boolean lost;
    String ref = "";
    Map<String, Object> release;
    final Map<String, String> assets = new TreeMap<>(), bytes = new TreeMap<>();

    TrustedAssetsTest(Path state, Path root, String sha) throws Exception {
        super(
                state,
                Files.createTempDirectory(state, "journal-"),
                root,
                sha,
                false,
                "1".repeat(64));
    }

    @Override
    void guard(String before) {
        require(before.equals(sha) && ++guards != stop, "Moved main");
    }

    @Override
    void push(String tip, String dest, String old) {
        require(
                old.equals("0".repeat(40)) && ref.isEmpty() && dest.startsWith("refs/tags/"),
                "Not create-only");
        writes++;
        ref = tip;
    }

    @Override
    Target lookup(String tag) {
        return new Target(ref, release);
    }

    @Override
    Object change(String method, String url, Map<String, ?> body) {
        writes++;

        if (method.equals("POST")) {
            require(release == null, "Repeated create");
            release = new HashMap<>(body);
            release.put("id", "9");
            release.put(
                    "upload_url",
                    "https://uploads.github.com/" + D + "/releases/9/assets{?name,label}");
        } else {
            require(method.equals("PATCH") && assets.containsKey(SUMS), "Public too early");
            release.putAll(body);
        }

        return release;
    }

    @Override
    Object upload(String url, String n, Path path) throws Exception {
        require(!assets.containsKey(SUMS) && !assets.containsKey(n), "Repeated upload");
        String id = Integer.toString(++uploads);
        writes++;
        assets.put(n, id);
        bytes.put(n, digest(path));

        if (lost) {
            throw new IOException("Lost response");
        }

        return Map.of("name", n, "state", "uploaded", "id", id);
    }

    @Override
    Remote inspect(String tag, Target t, boolean download) {
        return new Remote(
                tag,
                ref,
                "9",
                text(t.release(), "draft").equals("true"),
                Map.copyOf(assets),
                download ? Map.copyOf(bytes) : Map.of());
    }

    @Override
    Path invoke(Kind k, boolean repeat, boolean mac, Path nativeTree) {
        throw new AssertionError("Unexpected executor");
    }

    @Override
    List<Path> windows(Kind k) {
        throw new AssertionError("Unexpected dispatch");
    }

    interface Attempt {
        void run() throws Exception;
    }

    static int negatives;

    static void reject(Attempt action) throws Exception {
        try {
            action.run();
        } catch (IllegalStateException | IllegalArgumentException | IOException e) {
            negatives++;

            return;
        }

        throw new AssertionError("Unexpected success");
    }

    static Path directory(Path state) throws Exception {
        return Files.createTempDirectory(state, "fixture-");
    }

    static void gitGate(Path state) throws Exception {
        Path source = directory(state), deps = directory(state);

        git(source, "init", "--bare", "--template=", "-q");
        git(deps, "init", "--bare", "--template=", "-q");
        Path gitRoot = directory(state);
        git(gitRoot, "init", "--template=", "-q");
        String sha =
                git(
                        gitRoot,
                        "-c",
                        "user.name=Fixture",
                        "-c",
                        "user.email=test@example.invalid",
                        "commit-tree",
                        git(gitRoot, "write-tree"),
                        "-m",
                        "fixture");
        Path hook = gitRoot.resolve("src/dev/git-hooks/pre-push");
        Files.createDirectories(hook.getParent());
        Files.writeString(hook, "#!/bin/bash\nexit 1\n");
        require(hook.toFile().setExecutable(true, true), "Fixture hook");
        var gate =
                new AssetRegistry(state, directory(state), gitRoot, sha) {
                    @Override
                    String destination(String ref) {
                        return (ref.equals(MAIN) ? source : deps).toString();
                    }
                };
        String zero = "0".repeat(40), tag = "refs/tags/asset-fixture";
        reject(() -> gate.push(sha, MAIN, zero));
        require(git(source, "for-each-ref").isEmpty(), "Hook failure pushed");
        Files.writeString(
                hook,
                "#!/bin/bash\n"
                        + "read -r local_ref oid ref base\n"
                        + "[[ $oid == \"$EXPECT_OID\" && $ref == \"$EXPECT_REF\" && $base =="
                        + " \"$EXPECT_BASE\" ]]\n");
        reject(() -> gate.push(sha, MAIN, "1".repeat(40)));
        require(git(source, "for-each-ref").isEmpty(), "CAS failure pushed");
        gate.push(sha, MAIN, zero);
        gate.push(sha, tag, zero);
        require(
                git(source, "rev-parse", MAIN).equals(sha)
                        && git(deps, "rev-parse", tag).equals(sha),
                "Bare refs");
        reject(() -> gate.push(sha, tag, zero));
    }

    static final class QueueFixture extends TrustedAssets {
        final Path remote;
        int launches;
        boolean offline, blocked;

        QueueFixture(Path state, Path job, Path root, String tip, Path bare) throws Exception {
            super(state, job, root, tip, false, "2".repeat(64));
            remote = bare;
        }

        @Override
        String localTip() {
            return sha;
        }

        @Override
        String destination(String ref) {
            require(ref.equals(MAIN), "Fixture ref");

            return remote.toString();
        }

        @Override
        String mainRef() throws Exception {
            return git(remote, "rev-parse", MAIN);
        }

        @Override
        void authority(String expected) throws Exception {
            require(!offline && mainRef().equals(expected), "Publisher offline");
        }

        @Override
        void guard(String expected) throws Exception {
            require(!blocked && mainRef().equals(expected), "Old publisher");
        }

        @Override
        void cycle(List<Kind> kinds) throws Exception {
            require(
                    read(job.resolve("READY")).equals(sha) && mainRef().equals(sha),
                    "Early launch");
            launches++;
            record(job.resolve("DONE"), sha);
        }
    }

    static String fixtureCommit(Path repo, String... parents) throws Exception {
        var cmd =
                new java.util.ArrayList<>(
                        List.of(
                                "-c",
                                "user.name=Fixture",
                                "-c",
                                "user.email=fixture@example.invalid",
                                "commit-tree",
                                git(repo, "write-tree"),
                                "-m",
                                "local only"));

        cmd.addAll(List.of(parents));

        return git(repo, cmd.toArray(String[]::new));
    }

    static void queue(Path state, boolean outage) throws Exception {
        Path repo = directory(state), bare = directory(state), job = directory(state);

        git(repo, "init", "--template=", "-q");
        git(bare, "init", "--bare", "--template=", "-q");
        String old = fixtureCommit(repo), tip = fixtureCommit(repo, "-p", old);
        git(repo, "push", "-q", bare.toString(), old + ":" + MAIN);
        Path hook = repo.resolve("src/dev/git-hooks/pre-push");
        Files.createDirectories(hook.getParent());
        Files.writeString(
                hook,
                "#!/bin/bash\nread -r local_ref oid ref base\n[[ $ref == refs/heads/main ]]\n");
        require(hook.toFile().setExecutable(true, true), "Hook");
        Files.createDirectories(repo.resolve(AssetPins.KINDS).getParent());
        Files.copy(HERE.resolve(AssetPins.KINDS), repo.resolve(AssetPins.KINDS));
        var c = new QueueFixture(state, job, repo, tip, bare);
        c.blocked = true;
        reject(() -> c.start("push-main", tip, List.of()));
        require(c.mainRef().equals(old) && !Files.exists(job.resolve("READY")), "Old writer race");
        c.blocked = false;
        c.offline = outage;

        if (outage) {
            reject(() -> c.start("push-main", tip, List.of()));
            require(
                    c.launches == 0
                            && !Files.exists(job.resolve("READY"))
                            && c.mainRef().equals(tip),
                    "Unconfirmed execution");
            var restart = new QueueFixture(state, job, repo, tip, bare);
            restart.start("resume", tip, List.of());
            restart.start("resume", tip, List.of());
            require(restart.launches == 1, "Duplicate or missing restart");
            Path ambiguous = directory(state);
            record(ambiguous.resolve("push-intent"), old + " " + tip);
            var unknown = new QueueFixture(state, ambiguous, repo, tip, bare);
            reject(() -> unknown.start("resume", tip, List.of()));
            require(
                    unknown.launches == 0 && !Files.exists(ambiguous.resolve("READY")),
                    "Ambiguous push launched");
        } else {
            c.start("push-main", tip, List.of());
            require(c.launches == 1 && c.mainRef().equals(tip), "No automatic start");
            reject(() -> c.start("push-main", tip, List.of()));
        }
    }

    static void hostedChecks(Path state, String sha) throws Exception {
        var job =
                new HashMap<String, Object>(
                        Map.of(
                                "name",
                                "native-asset",
                                "run_attempt",
                                "1",
                                "labels",
                                List.of("windows-2022"),
                                "run_id",
                                "37",
                                "conclusion",
                                "success",
                                "head_sha",
                                sha));

        checkJob(job, "runs/37", sha, new java.util.HashSet<>());
        job.put("labels", List.of("self-hosted", "windows-2022"));
        reject(() -> checkJob(job, "runs/37", sha, new java.util.HashSet<>()));
        var artifact =
                new HashMap<String, Object>(
                        Map.of(
                                "id",
                                "18",
                                "name",
                                WINDOWS + "-asset-tree",
                                "expired",
                                "false",
                                "expires_at",
                                "2099-01-01T00:00:00Z",
                                "workflow_run",
                                Map.of(
                                        "id",
                                        "37",
                                        "head_sha",
                                        sha,
                                        "repository_id",
                                        "1",
                                        "head_repository_id",
                                        "1")));
        var seen = new java.util.HashSet<String>();
        checkArtifact(artifact, "runs/37", sha, seen);
        reject(() -> checkArtifact(artifact, "runs/37", sha, seen));
        reject(() -> checkArtifact(artifact, "runs/38", sha, new java.util.HashSet<>()));
        artifact.put("expires_at", "2000-01-01T00:00:00Z");
        reject(() -> checkArtifact(artifact, "runs/37", sha, new java.util.HashSet<>()));
        var dir = directory(state);
        Files.writeString(dir.resolve("Image"), "image");
        var descriptor = Map.of("sha256", hash("image"));
        Files.writeString(dir.resolve("development-kernel.json"), AssetPins.compact(descriptor));
        Files.writeString(
                dir.resolve("build.json"),
                AssetPins.compact(
                        Map.of(
                                "schema",
                                "1",
                                "runtime_accepted",
                                "false",
                                "stage",
                                "built-not-runtime-accepted",
                                "descriptor",
                                descriptor)));
        var common = directory(state);
        var extra = directory(state);
        Files.writeString(common.resolve("cmake.tar"), "common");
        Files.writeString(extra.resolve("android"), "secondary");
        var mounts = new java.util.ArrayList<String>();
        LinuxSandbox.mergedSources(mounts, common, extra, "/inputs");
        require(
                mounts.contains("/inputs/cmake.tar")
                        && mounts.contains("/inputs/android")
                        && mounts.contains("--remount-ro"),
                "Shadowed cache");
        Files.writeString(extra.resolve("cmake.tar"), "conflict");
        reject(() -> LinuxSandbox.mergedSources(mounts, common, extra, "/inputs"));
        AssetWorker.kernel(dir);
        Files.writeString(dir.resolve("Image"), "other");
        reject(() -> AssetWorker.kernel(dir));
    }

    static void hostChecks(String sha) throws Exception {
        var host = Map.of("uid", "501", "sdk", "15.5");
        String facts =
                "win22 20261226.1 Windows X64 github-hosted 25.0.5+8-LTS 3.31.10 1.13.1 0.15.2";
        var policy =
                Map.of(
                        "hosts",
                        Map.of(
                                "macos",
                                host,
                                "publisher",
                                Map.of("uid", "502"),
                                "windows",
                                Map.of("facts", facts)));

        AssetHost.match(policy, "macos", host);
        AssetHost.windows(policy, facts);
        reject(() -> AssetHost.match(policy, "macos", Map.of("uid", "501", "sdk", "15.4")));
        reject(() ->
                AssetHost.match(
                        Map.of("hosts", Map.of("macos", host, "publisher", host)), "macos", host));

        for (String bad :
                List.of(
                        "win22",
                        "github-hosted",
                        "25.0.5+8",
                        "3.31.10",
                        "1.13.1",
                        "0.15.2",
                        "X64")) {
            reject(() -> AssetHost.windows(policy, facts.replace(bad, "other")));
        }

        for (String name :
                List.of(
                        "SSH_AUTH_SOCK",
                        "GITHUB_TOKEN",
                        "GH_TOKEN",
                        "DYLD_INSERT_LIBRARIES",
                        "GIT_DIR",
                        "JAVA_TOOL_OPTIONS")) {
            reject(() -> AssetHost.environment(Map.of(name, "fixture"), true));
        }

        String lease = sha + " " + sha + " old-writers-frozen 120";
        checkLease(lease, sha, sha, 100);
        reject(() -> checkLease(lease, sha, sha, 120));
        reject(() -> checkLease(lease, "other", sha, 100));
    }

    boolean installFailure, wrongProof;
    int installations;
    Path source;

    @Override
    Remote download(String tag, Target t, boolean fetch, Path dest) throws Exception {
        for (Path f : files(source)) {
            Files.copy(f, dest.resolve(f.getFileName()));
        }

        return inspect(tag, t, fetch);
    }

    @Override
    Path exchange(Kind k, boolean repeat, boolean mac, Path downloaded, Remote release)
            throws Exception {
        require(
                !source.equals(downloaded)
                        && !mac
                        && expected(k, downloaded).equals(release.hashes()),
                "Not fresh downloads");
        installations++;
        require(!installFailure, "Synthetic offline installer failure");
        Path proof = directory(state);
        record(
                proof.resolve("receipt"),
                wrongProof
                        ? "wrong"
                        : receipt(
                                k,
                                release.commit(),
                                digest(root.resolve(AssetPins.TOOLCHAIN)),
                                release.hashes()));

        return proof;
    }

    static void publicReplay(TrustedAssetsTest c, Kind k, Path output) throws Exception {
        c.source = output;
        c.hits.clear();
        c.recheck(List.of(k));
        c.recheck(List.of(k));
        require(c.installations == 3 && !c.hits.contains(k.id()), "Cache skipped installation");
        c.installFailure = true;
        reject(() -> c.recheck(List.of(k)));
        c.installFailure = false;
        c.wrongProof = true;
        reject(() -> c.recheck(List.of(k)));
        c.wrongProof = false;
        var file = output.resolve(k.files().iterator().next());
        String original = Files.readString(file);
        Files.writeString(file, "unexpected");
        reject(() -> c.recheck(List.of(k)));
        Files.writeString(file, original);
        require(c.installations == 5 && c.writes == 5, "Accepted corrupted readback");
    }

    static void boundaries(Path state, Path packed, Path output, String sha) throws Exception {
        Path bad = directory(state);

        Files.createSymbolicLink(bad.resolve("Image"), packed);
        reject(() -> manifest(bad, Set.of("Image")));
        reject(() -> manifest(directory(state), Set.of("NOTICE")));

        for (String path : List.of("../file", "/abs", "a//b", "a\\b", ".", "A:foo", "file\n")) {
            reject(() -> child(bad, path));
        }

        Path zip = state.resolve("bad.zip");

        try (var z = new ZipOutputStream(Files.newOutputStream(zip))) {
            z.putNextEntry(new ZipEntry("../unsafe"));
            z.write(1);
        }

        reject(() -> unzip(zip, bad));
        var buffer = new ByteArrayOutputStream();
        send(new DataOutputStream(buffer), output);
        var encoded = buffer.toByteArray();
        encoded[encoded.length - 1] ^= 1;
        reject(() ->
                receive(new DataInputStream(new ByteArrayInputStream(encoded)), directory(state)));
        var run = new HashMap<String, Object>();

        for (String field : List.of("actor", "triggering_actor")) {
            run.put(field, Map.of("login", "owner"));
        }

        for (String field : List.of("repository", "head_repository")) {
            run.put(field, Map.of("full_name", REPO));
        }

        run.putAll(
                Map.of(
                        "event",
                        "workflow_dispatch",
                        "head_sha",
                        sha,
                        "head_branch",
                        "main",
                        "run_attempt",
                        "1",
                        "display_title",
                        "native-123",
                        "path",
                        ".github/workflows/" + WORKFLOW,
                        "workflow_id",
                        "13"));
        checkRun(run, "13", "owner", "123", sha);

        for (String field :
                List.of(
                        "event",
                        "head_sha",
                        "head_branch",
                        "run_attempt",
                        "display_title",
                        "path",
                        "workflow_id")) {
            var copy = new HashMap<>(run);
            copy.put(field, "foreign");
            reject(() -> checkRun(copy, "13", "owner", "123", sha));
        }
    }

    static void allReadbacks(Path state, Path tree, Kind k, Path output, String sha)
            throws Exception {
        var c = new TrustedAssetsTest(state, tree, sha);

        Files.writeString(output.resolve(SUMS), sums(manifest(output, k.files())));
        var hashes = expected(k, output);
        var r = new Remote(k.pinned(), sha, "19", false, Map.of(), hashes);
        c.source = tree;
        c.replay(k, output, r);
        require(c.installations == 1, "Fresh install not requested");

        for (String n : k.files()) {
            Path f = output.resolve(n);
            byte[] original = Files.readAllBytes(f);
            Files.writeString(f, "wrong");
            reject(() -> c.replay(k, output, r));
            Files.write(f, original);
        }

        require(c.installations == 1 && c.writes == 0, "Corrupt download reached worker");
    }

    static int roundTrip(Path state, Path tree, String sha, List<Kind> all, AssetPins tool)
            throws Exception {
        int copies = 0;
        var payloads = new TreeMap<String, Path>();

        for (Kind k : all) {
            Path a = directory(state), b = directory(state);

            for (String n : k.files()) {
                String value = "fixture " + k.id() + " " + n;

                if (n.equals("development-kernel.json")) {
                    var pin =
                            tool.pins(AssetPins.read(tree.resolve(AssetPins.TOOLCHAIN)), k.id())
                                    .getFirst();
                    pin.remove("url");
                    pin.put("sha256", hash("fixture " + k.id() + " Image"));
                    value = AssetPins.pretty(pin);
                }

                Files.writeString(a.resolve(n), value);
                Files.writeString(b.resolve(n), value);
            }

            compare(k, a, b);
            copies += 2;
            require(!tool.differing(k.id(), a).isEmpty(), "Expected pin change");
            tool.write(k.id(), a, k.tag());
            require(
                    tool.differing(k.id(), a).isEmpty() && tool.release(k.id()).equals(k.tag()),
                    "Pin roundtrip");
            Files.writeString(b.resolve(k.files().iterator().next()), "other");
            reject(() -> compare(k, a, b));
            payloads.put(k.id(), a);
            allReadbacks(state, tree, kind(tree, tool, k.id()), a, sha);
        }

        for (Kind k : all) {
            require(tool.key(k.id()).equals(k.key()), "Output changed a key");
        }

        AssetShadowTest.check(directory(state), tree, payloads);
        AssetRegressionTest.chain(state, HERE, sha, all, payloads);

        return copies;
    }

    public static void main(String[] args) throws Exception {
        var state = directory(Path.of(args[0]).toRealPath());
        String sha = git(HERE, "rev-parse", "HEAD");
        Path tree = snapshot(directory(state), HERE, sha);
        var all = plan(tree);

        require(
                all.size() == 15
                        && all.stream().mapToInt(k -> k.pins().size()).sum() == 112
                        && all.stream().mapToInt(k -> k.files().size()).sum() == 132,
                "Catalog coverage");
        Path packed = directory(state).resolve("tree.pack");
        pack(tree, sha, packed);
        Path isolated = directory(state);
        git(isolated, "init", "--template=", "-q");
        Files.writeString(isolated.resolve(".git/shallow"), sha + "\n");
        run(command(isolated, "git", "index-pack", "--stdin").redirectInput(packed.toFile()));
        checkout(isolated, sha);
        require(plan(isolated).equals(all), "Pack changed keys");
        record(state.resolve("policy"), "1".repeat(64));
        record(
                state.resolve("inventory.json"),
                AssetPins.compact(
                        Map.of(
                                "hosts",
                                Map.of("fixture", "only"),
                                "linux",
                                Map.of(all.getFirst().id(), Map.of("manifest", "fixture")))));
        AssetRegressionTest.runs(state, sha);
        AssetRegressionTest.windowsTools(state);
        AssetRegressionTest.contents(state);
        AssetRegressionTest.sidecars(directory(state), sha, all);
        AssetRegressionTest.mac(state);
        AssetRegressionTest.shadow(
                state,
                sha,
                all.stream().filter(k -> k.id().equals(WINDOWS)).findFirst().orElseThrow());
        AssetRegressionTest.draft(
                state,
                tree,
                sha,
                all.stream().filter(k -> k.id().equals("e2fs-helpers")).findFirst().orElseThrow());

        if (args.length == 2 && !args[1].isBlank()) {
            AssetRegressionTest.wire(
                    state,
                    tree,
                    sha,
                    all.stream()
                            .filter(k -> k.id().startsWith("kernel-"))
                            .findFirst()
                            .orElseThrow(),
                    Path.of(args[1]).toRealPath());
        }

        var publisher = new TrustedAssetsTest(state, tree, sha);

        var tool = new AssetPins(tree);
        int copies = roundTrip(state, tree, sha, all, tool);
        var original = all.getFirst();
        var k = kind(tree, tool, original.id());
        Path output = directory(state);

        for (String n : k.files()) {
            Files.writeString(output.resolve(n), "fixture " + k.id() + " " + n);
        }

        Files.writeString(output.resolve(SUMS), sums(manifest(output, k.files())));
        var expected = expected(k, output);
        var publicRelease = publisher.publish(k, output, expected);
        require(!publicRelease.draft() && publisher.writes == 5, "Publication");
        publisher.publish(k, output, expected);
        require(publisher.writes == 5, "Duplicate writes");
        publisher.builds.put(k.id(), sha);
        publisher.known.put(k.id(), publicRelease);
        publisher.source = output;
        publisher.recheck(List.of(k));
        publisher.remember(k);
        Path cached = publisher.cache(k);
        String inventory = read(state.resolve("inventory.json"));
        record(
                state.resolve("inventory.json"),
                "{\"cache\":{\"cache-manifest.tsv\":\"changed\"}," + inventory.substring(1));
        require(!cached.equals(publisher.cache(k)), "Unbound inventory cache");
        record(state.resolve("inventory.json"), inventory);
        publisher.preflight(k);
        publisher.build(k);
        require(publisher.hits.contains(k.id()), "Cache hit");
        publisher.recheck(List.of(k));
        require(publisher.installations == 1, "Cache hit contacted installer");
        String proof = read(cached);
        record(cached, proof + "changed");
        reject(() -> publisher.recheck(List.of(k)));
        record(cached, proof);
        publicReplay(publisher, k, output);

        publisher.bytes.put(SUMS, "a".repeat(64));
        reject(() -> publisher.preflight(k));
        reject(() -> publisher.publish(k, output, expected));
        require(publisher.writes == 5, "Repaired foreign bytes");
        var interrupted = new TrustedAssetsTest(state, tree, sha);
        interrupted.stop = 4;
        reject(() -> interrupted.publish(k, output, expected));
        require(
                interrupted.uploads == 1 && text(interrupted.release, "draft").equals("true"),
                "Drift barrier");
        interrupted.publish(k, output, expected);
        require(interrupted.uploads == 2, "Resume");
        var lost = new TrustedAssetsTest(state, tree, sha);
        lost.lost = true;
        reject(() -> lost.publish(k, output, expected));
        reject(() -> lost.publish(k, output, expected));
        require(lost.uploads == 1, "Ambiguous response");
        var foreign = new TrustedAssetsTest(state, tree, sha);
        foreign.ref = sha;
        reject(() -> foreign.publish(k, output, expected));
        require(foreign.writes == 0, "Foreign tag");
        var collision =
                new Kind(
                        k.id(),
                        k.key().substring(0, 8) + "0".repeat(56),
                        k.pinned(),
                        k.pins(),
                        k.files(),
                        k.notes());
        reject(() -> publisher.publish(collision, output, expected));

        for (String mode :
                List.of(
                        "push",
                        "pull_request",
                        "pull_request_target",
                        "workflow_run",
                        "fork",
                        "Pin",
                        "--dry-run")) {
            reject(() -> mode(mode));
        }

        reject(() -> valid("main", SHA));
        reject(() -> parse("{\"a\":1,\"a\":1}"));
        gitGate(state);
        queue(state, false);
        queue(state, true);
        hostChecks(sha);
        hostedChecks(state, sha);
        boundaries(state, packed, output, sha);

        System.out.println(
                "PASS: "
                        + all.size()
                        + " routes, "
                        + copies
                        + " synthetic copies, 112 pin roundtrips, 20 extras, exact pack, draft"
                        + " resume, zero duplicate writes, cache, "
                        + negatives
                        + " rejections");
    }
}

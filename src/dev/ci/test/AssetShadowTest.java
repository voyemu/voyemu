import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

// Real plan, preflight, cache, DONE and readback. Only the GitHub transport is synthetic.
@SuppressWarnings("DefaultPackage")
final class AssetShadowTest extends TrustedAssets {
    final Map<String, Path> payloads;
    final Map<String, Kind> routes = new TreeMap<>();
    int reads;

    AssetShadowTest(
            Path state, Path job, Path repo, String source, Map<String, Path> files, boolean audit)
            throws Exception {
        super(
                state,
                job,
                snapshot(AssetRegressionTest.dir(job), repo, source),
                source,
                audit,
                digest(state.resolve("inventory.json")));
        shadow = audit;
        readOnly = true;
        payloads = files;

        for (var k : plan(root)) {
            routes.put(k.tag(), k);
        }
    }

    @Override
    String mainRef() {
        return sha;
    }

    @Override
    void authority(String expected) {
        require(expected.equals(sha), "Wrong source");
    }

    @Override
    void guard(String expected) {
        throw new AssertionError("Writer");
    }

    @Override
    void push(String oid, String ref, String before) {
        throw new AssertionError("Push");
    }

    @Override
    Process connect(Kind k, boolean repeat, boolean mac) {
        throw new AssertionError("SSH " + k.id());
    }

    @Override
    Object change(String method, String url, Map<String, ?> body) {
        throw new AssertionError(method);
    }

    @Override
    Object upload(String url, String n, Path file) {
        throw new AssertionError("Upload");
    }

    @Override
    List<Path> windows(Kind k) {
        throw new AssertionError("Dispatch");
    }

    @Override
    Target lookup(String tag) {
        return new Target(
                sha, Map.of("name", tag, "body", notes(routes.get(tag), sha), "draft", "false"));
    }

    @Override
    Remote download(String tag, Target target, boolean fetch, Path dest) throws Exception {
        Kind k = routes.get(tag);
        Path output = payloads.get(k.id());
        var hashes = expected(k, output);

        if (dest != null) {
            for (Path p : files(output)) {
                Files.copy(p, dest.resolve(p.getFileName()));
            }

            reads++;
        }

        return new Remote(tag, sha, "5", false, hashes, hashes);
    }

    void seed(List<Kind> all) throws Exception {
        for (Kind k : all) {
            var r = inspect(k.tag(), lookup(k.tag()), true);
            known.put(k.id(), r);
            builds.put(k.id(), sha);
            record(
                    attempt.resolve("installed-" + k.id()),
                    receipt(k, sha, digest(root.resolve(AssetPins.TOOLCHAIN)), r.hashes())
                            + "\n"
                            + r.receipt());
            remember(k);

            if (!shadow) {
                record(job.resolve("finished-" + k.id()), sha + "\n" + r.receipt());
            }
        }
    }

    void noWork(int count) throws Exception {
        require(reads == count && hits.size() == count, "Wrong number of reverified receipts");

        try (var entries = Files.list(attempt)) {
            require(
                    entries.noneMatch(p ->
                            p.getFileName().toString().matches("(request-|result-).*|source.pack")),
                    "Worker staging");
        }
    }

    static void check(Path state, Path repo, Map<String, Path> files) throws Exception {
        git(repo, "add", AssetPins.TOOLCHAIN);
        String source = TrustedAssetsTest.fixtureCommit(repo, "-p", git(repo, "rev-parse", "HEAD"));
        Path root = snapshot(AssetRegressionTest.dir(state), repo, source);
        var all = plan(root);
        var linux = new TreeMap<String, Object>();

        for (Kind k : all) {
            linux.put(k.id(), Map.of("key", k.key()));
        }

        record(
                state.resolve("inventory.json"),
                AssetPins.compact(Map.of("linux", linux, "macos", Map.of(MAC, linux.get(MAC)))));
        record(state.resolve("policy"), hash("policy"));
        Path job = AssetRegressionTest.dir(state);
        var miss = new AssetShadowTest(state, job, repo, source, files, true);
        TrustedAssetsTest.reject(() -> miss.start("shadow", source, all));
        miss.noWork(0);
        require(!Files.exists(job.resolve("DONE")), "Miss marked complete");
        Path filled = AssetRegressionTest.dir(state);
        var full = new AssetShadowTest(state, filled, repo, source, files, true);
        full.seed(all);
        full.start("shadow", source, all);
        full.noWork(15);
        require(read(filled.resolve("DONE")).equals(source), "No shadow result");
        var again = new AssetShadowTest(state, filled, repo, source, files, true);
        again.start("resume", source, all);
        again.noWork(15);
        Path done = AssetRegressionTest.dir(state);
        record(done.resolve("READY"), source);
        record(done.resolve("DONE"), source);
        var resume = new AssetShadowTest(state, done, repo, source, files, false);
        resume.seed(all);
        resume.start("resume", source, all);
        resume.noWork(15);
        Path cache = resume.cache(all.getFirst());
        record(cache, read(cache) + "changed");
        var bad = new AssetShadowTest(state, done, repo, source, files, false);
        TrustedAssetsTest.reject(() -> bad.start("resume", source, all));
        Files.delete(cache);
        var absent = new AssetShadowTest(state, done, repo, source, files, false);
        TrustedAssetsTest.reject(() -> absent.start("resume", source, all));
        absent.noWork(0);
        System.out.println(
                "Shadow miss, 15 hits, shadow DONE, writer DONE, damaged/missing DONE cache: no"
                        + " SSH, staging, push, POST/PATCH, upload or dispatch");
    }
}

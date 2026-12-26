import static java.nio.file.StandardOpenOption.READ;
import static java.nio.file.StandardOpenOption.WRITE;

import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.TreeMap;
import java.util.TreeSet;

@SuppressWarnings("DefaultPackage")
class AssetRegistry extends AssetProtocol {
    static final String REPO = "voyemu/voyemu",
            DEPS = REPO + "-deps",
            V = "repos/" + REPO,
            D = "repos/" + DEPS;
    static final String MAIN = "refs/heads/main",
            ORIGIN = "git@github.com:" + REPO + ".git",
            TARGET = "git@github.com:" + DEPS + ".git";
    final Path state, job, root;
    final String sha;
    String approved;
    boolean readOnly;
    String policyId, inventoryId;

    AssetRegistry(Path state, Path job, Path root, String sha) {
        this.state = state;
        this.job = job;
        this.root = root;
        this.sha = valid(sha, SHA);
        this.approved = this.sha;
    }

    static void record(Path dst, String value) throws Exception {
        Path tmp = Files.createTempFile(dst.getParent(), "intent-", ".tmp");

        Files.writeString(tmp, value + "\n");

        try (var f = FileChannel.open(tmp, WRITE)) {
            f.force(true);
        }

        Files.move(tmp, dst, StandardCopyOption.ATOMIC_MOVE);

        try (var dir = FileChannel.open(dst.getParent(), READ)) {
            dir.force(true);
        }
    }

    static String read(Path file) throws Exception {
        return Files.readString(file).strip();
    }

    void once(String op, String value) throws Exception {
        Path path = job.resolve(name(op));

        require(!Files.exists(path), "Unresolved or duplicate operation: " + op);
        record(path, value);
    }

    static Object parse(String s) {
        return new AssetPins.Json(s).parse();
    }

    Object get(String url) throws Exception {
        return parse(run(root, "gh", "api", "--hostname", "github.com", url));
    }

    List<Object> pages(String url, String member) throws Exception {
        var result = new ArrayList<>();

        for (Object page :
                (List<?>)
                        parse(
                                run(
                                        root,
                                        "gh",
                                        "api",
                                        "--hostname",
                                        "github.com",
                                        "--paginate",
                                        "--slurp",
                                        url + (url.contains("?") ? "&" : "?") + "per_page=100"))) {
            result.addAll((List<?>) (member.isEmpty() ? page : field(page, member)));
        }

        return result;
    }

    Object change(String method, String url, Map<String, ?> body) throws Exception {
        require(!readOnly, "Read-only audit");
        Path input = Files.createTempFile(job, "request-", ".json");

        Files.writeString(input, AssetPins.compact(body));
        String result =
                run(
                        root,
                        "gh",
                        "api",
                        "--hostname",
                        "github.com",
                        "-X",
                        method,
                        url,
                        "--input",
                        input.toString());

        return result.isEmpty() ? Map.of() : parse(result);
    }

    static String id(Object obj) {
        return valid(text(obj, "id"), "[1-9][0-9]*");
    }

    String mainRef() throws Exception {
        return valid(text(get(V + "/git/ref/heads/main"), "object", "sha"), SHA);
    }

    void authority(String expected) throws Exception {
        for (String repo : List.of(V, D)) {
            Object info = get(repo);
            require(
                    ("repos/" + text(info, "full_name")).equals(repo)
                            && (readOnly || text(info, "permissions", "push").equals("true"))
                            && text(info, "archived").equals("false"),
                    "No authority");
        }

        require(
                text(get("user"), "login")
                        .equals(
                                text(
                                        AssetPins.read(state.resolve("inventory.json")),
                                        "publisherLogin")),
                "Publisher account changed");
        require(mainRef().equals(expected), "Main moved");
    }

    void guard(String expected) throws Exception {
        require(!readOnly, "Read-only audit");
        authority(expected);
        require(
                read(state.resolve("policy")).equals(policyId)
                        && digest(state.resolve("inventory.json")).equals(inventoryId),
                "Changed policy");
        var inventory = AssetPins.read(state.resolve("inventory.json"));
        String retired = valid(text(inventory, "retiredWorkflow"), SHA);
        require(retired.equals("438bba3bc3b647250ddcc2439fe40bfe4f4b0c30"), "Unreviewed workflow");
        require(
                git(root, "rev-parse", expected + ":.github/workflows/assets.yml").equals(retired)
                        && git(root, "rev-parse", sha + ":.github/workflows/assets.yml")
                                .equals(retired),
                "Old Assets workflow");
        String lease = read(state.resolve("exclusive"));
        checkLease(lease, approved, inventoryId, java.time.Instant.now().getEpochSecond());

        stableRuns();

        require(lease.equals(read(state.resolve("exclusive"))), "Writer lease changed");
        checkLease(lease, approved, inventoryId, java.time.Instant.now().getEpochSecond());
        require(mainRef().equals(expected), "Publisher lost branch");
        // Neither a local lease nor a GET fences reruns or other writers after that GET.
        // This distribution is shadow-only until a server-enforced writer fence exists.
        throw new IllegalStateException("No server-enforced exclusive writer; shadow only");
    }

    void stableRuns() throws Exception {
        String workflow = V + "/actions/workflows/assets.yml";
        String workflowId = id(get(workflow));
        var first = runSnapshot(workflow, workflowId);

        require(
                first.equals(runSnapshot(workflow, workflowId))
                        && id(get(workflow)).equals(workflowId),
                "Unstable workflow history");
    }

    List<String> runSnapshot(String workflow, String workflowId) throws Exception {
        var rows = new ArrayList<String>();
        var ids = new TreeSet<String>();
        int count = -1;

        for (int page = 1; ; page++) {
            var response = get(workflow + "/runs?per_page=100&page=" + page);
            int total = Integer.parseInt(text(response, "total_count"));

            if (page == 1) {
                count = total;
            }

            var runs = (List<?>) field(response, "workflow_runs");
            require(
                    total == count
                            && count >= 0
                            && runs.size() == Math.min(100, count - rows.size()),
                    "Incomplete workflow history");

            for (var run : runs) {
                require(
                        ids.add(id(run))
                                && text(run, "workflow_id").equals(workflowId)
                                && text(run, "status").equals("completed")
                                && !text(run, "conclusion").isBlank(),
                        "Active or ambiguous Assets run");
                rows.add(
                        id(run)
                                + " "
                                + valid(text(run, "run_attempt"), "[1-9][0-9]*")
                                + " "
                                + valid(text(run, "head_sha"), SHA)
                                + " "
                                + text(run, "conclusion"));
            }

            if (rows.size() == count) {
                return rows;
            }
        }
    }

    static void checkLease(String lease, String sha, String inputs, long now) {
        String[] parts = lease.split(" ");

        require(
                parts.length == 4
                        && parts[0].equals(sha)
                        && parts[1].equals(inputs)
                        && parts[2].equals("old-writers-frozen")
                        && Long.parseLong(parts[3]) > now
                        && Long.parseLong(parts[3]) - now <= 86400,
                "No exclusive writer window");
    }

    String destination(String ref) {
        return ref.equals(MAIN) ? ORIGIN : TARGET;
    }

    void push(String oid, String ref, String before) throws Exception {
        require(!readOnly, "Read-only audit");
        Path hooks = root.resolve("src/dev/git-hooks"),
                gate = Files.createTempDirectory(job, "gate-");

        require(Files.isExecutable(hooks.resolve("pre-push")), "Missing pre-push");
        Path hook =
                Files.writeString(
                        gate.resolve("pre-push"),
                        """
                        #!/bin/bash
                        set -euo pipefail
                        read -r local_ref oid ref base extra
                        [[ $oid == "$EXPECT_OID" && $ref == "$EXPECT_REF" && $base == "$EXPECT_BASE" && -z $extra ]] || exit 1
                        if read -r another; then exit 1; fi
                        printf '%s %s %s %s\\n' "$local_ref" "$oid" "$ref" "$base" | src/dev/git-hooks/pre-push "$@"
                        """);
        require(hook.toFile().setExecutable(true, true), "Hook mode");
        var cmd =
                command(
                        root,
                        "git",
                        "-c",
                        "core.hooksPath=" + gate,
                        "push",
                        "--porcelain",
                        destination(ref),
                        oid + ":" + ref);
        cmd.environment()
                .putAll(Map.of("EXPECT_OID", oid, "EXPECT_REF", ref, "EXPECT_BASE", before));
        String result = run(cmd);
        require(
                result.lines()
                                .filter(l ->
                                        l.contains(":" + ref + "\t")
                                                && (l.startsWith(" \t") || l.startsWith("*\t")))
                                .count()
                        == 1,
                "No confirmed update");
    }

    record Target(String commit, Object release) {}

    Target lookup(String tag) throws Exception {
        name(tag);
        String commit = "";

        for (Object ref : pages(D + "/git/matching-refs/tags/" + tag, "")) {
            if (text(ref, "ref").equals("refs/tags/" + tag)) {
                require(
                        commit.isEmpty() && text(ref, "object", "type").equals("commit"),
                        "Tag conflict");
                commit = valid(text(ref, "object", "sha"), SHA);
            }
        }

        Object release = null;

        for (Object r : pages(D + "/releases", "")) {
            if (text(r, "tag_name").equals(tag)) {
                require(
                        release == null
                                && !commit.isEmpty()
                                && text(r, "prerelease").equals("false"),
                        "Release conflict");
                release = r;
            }
        }

        return new Target(commit, release);
    }

    static String notes(Kind k, String source) {
        return k.notes()
                + " Built at "
                + source
                + " of "
                + REPO
                + " with the input key "
                + k.key()
                + ".";
    }

    record Remote(
            String tag,
            String commit,
            String release,
            boolean draft,
            Map<String, String> assets,
            Map<String, String> hashes) {
        String receipt() {
            return tag
                    + " "
                    + commit
                    + " "
                    + release
                    + "\n"
                    + assets
                    + "\n"
                    + sums(hashes).stripTrailing();
        }
    }

    Remote inspect(String tag, Target target, boolean download) throws Exception {
        return download(tag, target, download, null);
    }

    Remote download(String tag, Target target, boolean download, Path destination)
            throws Exception {
        var r = Objects.requireNonNull(target.release, "Missing release " + tag);
        String rid = id(r);
        boolean draft = text(r, "draft").equals("true");
        var assets = new TreeMap<String, String>();
        var hashes = new TreeMap<String, String>();
        var folded = new TreeSet<String>(String.CASE_INSENSITIVE_ORDER);

        for (Object asset : pages(D + "/releases/" + rid + "/assets", "")) {
            String n = name(text(asset, "name")), aid = id(asset);
            long size = Long.parseLong(text(asset, "size"));
            require(
                    size > 0
                            && size <= MAX
                            && folded.add(n)
                            && text(asset, "state").equals("uploaded")
                            && !assets.containsValue(aid),
                    "Incomplete or duplicate asset");
            assets.put(n, aid);

            if (download) {
                Path tmp = Files.createTempDirectory(job, "read-").resolve(n);

                try {
                    file(
                            draft
                                    ? command(
                                            root,
                                            "gh",
                                            "api",
                                            "--hostname",
                                            "github.com",
                                            "-H",
                                            "Accept: application/octet-stream",
                                            D + "/releases/assets/" + aid)
                                    : command(
                                            root,
                                            "curl",
                                            "-q",
                                            "-fsSL",
                                            "--max-time",
                                            "1800",
                                            "--proto",
                                            "=https",
                                            "--proto-redir",
                                            "=https",
                                            "--max-filesize",
                                            Long.toString(size),
                                            AssetPins.RELEASES + tag + "/" + n),
                            tmp);
                    String hash = digest(tmp);
                    Object d = map(asset).get("digest");
                    require(
                            Files.size(tmp) == size
                                    && (!(d instanceof String) || d.equals("sha256:" + hash)),
                            "Download mismatch");
                    hashes.put(n, hash);

                    if (destination != null) {
                        require(!draft, "Public files only");
                        Files.createLink(destination.resolve(n), tmp);
                    }

                    if (n.equals(SUMS)) {
                        require(size <= 1048576, "Oversize manifest");
                        record(job.resolve("sums-" + tag), Files.readString(tmp).stripTrailing());
                    }
                } finally {
                    Files.deleteIfExists(tmp);
                    Files.delete(tmp.getParent());
                }
            }
        }

        return new Remote(tag, target.commit, rid, draft, assets, hashes);
    }

    static void checkHashes(Remote remote, Map<String, String> expected, boolean partial) {
        require(
                expected.entrySet().containsAll(remote.hashes.entrySet())
                        && ((partial && !remote.hashes.containsKey(SUMS))
                                || remote.hashes.equals(expected)),
                "Different release bytes");
    }

    void checkNotes(Kind k, Target t, String source) {
        require(
                t.commit.equals(source)
                        && text(t.release, "name").equals(k.tag())
                        && text(t.release, "body").equals(notes(k, source)),
                "Tag/key collision: " + k.tag());
    }

    Object upload(String url, String n, Path file) throws Exception {
        require(!readOnly, "Read-only audit");

        return parse(
                run(
                        root,
                        "gh",
                        "api",
                        "--hostname",
                        "github.com",
                        "-X",
                        "POST",
                        url + "?name=" + n.replace("+", "%2B"),
                        "-H",
                        "Content-Type: application/octet-stream",
                        "--input",
                        file.toString()));
    }

    void seal(Kind k, Path dir, Map<String, String> expected) throws Exception {
        String tag = k.tag();

        require(
                expected.containsKey(SUMS) && expected.equals(TrustedAssets.expected(k, dir)),
                "Missing checksums or local candidate changed");
        String body = sha + " " + k.key() + "\n" + sums(expected);
        Path path = job.resolve("manifest-" + tag);

        if (!Files.exists(path)) {
            require(
                    !Files.exists(job.resolve("tag-intent-" + tag))
                            && !Files.exists(job.resolve("draft-" + tag)),
                    "Missing original manifest");
            once("manifest-" + tag, body);
            require(path.toFile().setReadOnly(), "Manifest permissions");
        }

        require(Files.readString(path).equals(body + "\n"), "Changed publication manifest");
    }

    void checkpoint(Kind k, Remote remote, Map<String, String> expected) throws Exception {
        String tag = k.tag();

        checkHashes(remote, expected, remote.draft());
        require(remote.assets().keySet().equals(remote.hashes().keySet()), "Missing asset digest");

        if (!remote.draft() && !Files.exists(job.resolve("draft-intent-" + tag))) {
            return;
        }

        String rid = remote.release();
        require(
                read(job.resolve("draft-" + tag)).equals(rid)
                        && read(job.resolve("tag-" + tag)).equals(sha)
                        && remote.commit().equals(sha),
                "Wrong draft owner");

        for (String n : expected.keySet()) {
            String op = "upload-" + tag + "-" + n;
            Path intent = job.resolve("intent-" + op), proof = job.resolve(op);

            if (remote.assets().containsKey(n)) {
                require(
                        read(intent).equals(rid) && read(proof).equals(remote.assets().get(n)),
                        "Unconfirmed upload");
            } else {
                require(
                        !Files.exists(intent) && !Files.exists(proof),
                        "Missing or uncertain upload");
            }
        }

        require(
                remote.draft()
                        ? !Files.exists(job.resolve("public-intent-" + tag))
                        : read(job.resolve("public-" + tag)).equals(rid),
                "Ambiguous publication");
    }

    Remote publish(Kind k, Path dir, Map<String, String> expected) throws Exception {
        expected = Map.copyOf(expected);
        seal(k, dir, expected);

        String tag = k.tag();
        Path owner = job.resolve("draft-" + tag);
        Target t = lookup(tag);

        if (t.commit.isEmpty()) {
            guard(sha);
            seal(k, dir, expected);
            once("tag-intent-" + tag, sha);
            push(sha, "refs/tags/" + tag, "0".repeat(40));
            t = lookup(tag);
            require(t.commit.equals(sha) && t.release == null, "Tag race");
            once("tag-" + tag, sha);
        }

        if (t.release == null) {
            require(
                    read(job.resolve("tag-" + tag)).equals(sha) && t.commit.equals(sha),
                    "Foreign tag");
            guard(sha);
            seal(k, dir, expected);
            once("draft-intent-" + tag, sha);
            var r =
                    change(
                            "POST",
                            D + "/releases",
                            Map.of(
                                    "tag_name",
                                    tag,
                                    "name",
                                    tag,
                                    "body",
                                    notes(k, sha),
                                    "draft",
                                    new AssetPins.Literal("true"),
                                    "prerelease",
                                    new AssetPins.Literal("false"),
                                    "make_latest",
                                    "false"));
            require(text(r, "draft").equals("true"), "Draft required");
            once("draft-" + tag, id(r));
            t = lookup(tag);
        }

        checkNotes(k, t, sha);
        var before = inspect(tag, t, true);
        checkpoint(k, before, expected);

        if (before.draft) {
            String rid = read(owner);
            require(before.release.equals(rid), "Foreign draft");
            var known = new TreeMap<>(before.assets);
            var names = new ArrayList<>(new TreeSet<>(expected.keySet()));
            names.remove(SUMS);
            names.add(SUMS);

            for (String n : names) {
                String op = "upload-" + tag + "-" + n;

                if (known.containsKey(n)) {
                    require(read(job.resolve(op)).equals(known.get(n)), "Unconfirmed upload");
                    continue;
                }

                guard(sha);
                t = lookup(tag);
                checkNotes(k, t, sha);
                var current = inspect(tag, t, true);
                checkpoint(k, current, expected);
                seal(k, dir, expected);
                require(
                        current.draft
                                && current.release.equals(rid)
                                && current.assets.equals(known),
                        "Draft moved");
                String url = "https://uploads.github.com/" + D + "/releases/" + rid + "/assets";
                require(
                        text(t.release, "upload_url").equals(url + "{?name,label}")
                                && digest(dir.resolve(n)).equals(expected.get(n)),
                        "Upload destination or bytes");
                once("intent-" + op, rid);
                var a = upload(url, n, dir.resolve(n));
                require(
                        text(a, "name").equals(n) && text(a, "state").equals("uploaded"),
                        "Upload failed");
                once(op, id(a));
                known.put(n, id(a));
            }

            t = lookup(tag);
            checkNotes(k, t, sha);
            Remote complete = inspect(tag, t, true);
            require(
                    complete.draft && complete.release.equals(rid) && complete.assets.equals(known),
                    "Draft changed");
            checkHashes(complete, expected, false);
            checkpoint(k, complete, expected);
            seal(k, dir, expected);
            guard(sha);
            once("public-intent-" + tag, rid);
            var r =
                    change(
                            "PATCH",
                            D + "/releases/" + rid,
                            Map.of(
                                    "draft",
                                    new AssetPins.Literal("false"),
                                    "make_latest",
                                    "false"));
            require(id(r).equals(rid) && text(r, "draft").equals("false"), "Not public");
            once("public-" + tag, rid);
            t = lookup(tag);
            checkNotes(k, t, sha);
            var result = inspect(tag, t, true);
            require(
                    !result.draft && result.assets.equals(known) && result.release.equals(rid),
                    "Public release changed");
            checkHashes(result, expected, false);

            return result;
        }

        return before;
    }
}

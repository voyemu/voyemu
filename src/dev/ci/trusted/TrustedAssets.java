import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

@SuppressWarnings("DefaultPackage")
public class TrustedAssets extends WindowsNative {
    final AssetPins pins;
    final Path attempt;
    final boolean verify;
    boolean shadow, cacheOnly;
    final Map<String, AssetPins> sources = new HashMap<>();
    final String inputs;
    final Map<String, Remote> known = new HashMap<>();
    final Map<String, Path> outputs = new HashMap<>();
    final Map<String, String> builds = new HashMap<>();
    final Set<String> hits = new HashSet<>();

    TrustedAssets(Path state, Path job, Path root, String sha, boolean verify, String inputs)
            throws Exception {
        super(state, job, root, sha);
        this.verify = verify;
        this.inputs = inputs;
        inventoryId = inputs;
        attempt = root.getParent();
        pins = new AssetPins(root);
    }

    static Path snapshot(Path dir, Path repo, String oid) throws Exception {
        Path root = Files.createDirectory(dir.resolve("tree"));

        git(root, "init", "--template=", "-q");
        Path objects =
                Path.of(git(repo, "rev-parse", "--path-format=absolute", "--git-path", "objects"))
                        .toRealPath();
        Files.writeString(root.resolve(".git/objects/info/alternates"), objects + "\n");
        checkout(root, valid(oid, SHA));

        return root;
    }

    static void pack(Path root, String sha, Path pack) throws Exception {
        var ids = pack.resolveSibling(pack.getFileName() + ".objects");

        Files.writeString(
                ids,
                sha
                        + "\n"
                        + git(root, "rev-parse", sha + "^{tree}")
                        + "\n"
                        + git(root, "ls-tree", "-rt", "--format=%(objectname)", sha)
                        + "\n");
        file(command(root, "git", "pack-objects", "--stdout").redirectInput(ids.toFile()), pack);
        Files.delete(ids);
    }

    String contract(Kind k) throws Exception {
        // Bind the entire reviewed inventory, including the secondary cache and both hosts.
        // The verifier also depends on sources outside the per-kind recipe pathspecs.
        var inventory = digest(state.resolve("inventory.json"));
        var verifier =
                git(root, "ls-tree", "-r", sha, "--", "src/app", "src/dev", "profiles")
                        .lines()
                        .filter(line -> !line.endsWith("\t" + AssetPins.TOOLCHAIN))
                        .toList();

        return hash(
                "4\n"
                        + k.key()
                        + "\n"
                        + inventory
                        + "\n"
                        + String.join("\n", verifier)
                        + "\n"
                        + read(state.resolve("policy")));
    }

    String selection(Kind k) throws Exception {
        return hash(
                AssetPins.compact(
                        pins.pins(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), k.id())));
    }

    void remember(Kind k) throws Exception {
        Remote r = known.get(k.id());
        String pin = digest(root.resolve(AssetPins.TOOLCHAIN));
        String installed = receipt(k, r.commit(), pin, r.hashes());

        require(
                read(attempt.resolve("installed-" + k.id())).equals(installed + "\n" + r.receipt()),
                "No installation proof");
        record(
                cache(k),
                contract(k)
                        + "\n"
                        + builds.get(k.id())
                        + "\n"
                        + selection(k)
                        + "\n"
                        + pin
                        + "\n"
                        + installed
                        + "\n"
                        + r.receipt());
    }

    void cached(Kind k, Remote r) throws Exception {
        String[] lines = read(cache(k)).split("\n", 6);

        require(
                lines.length == 6
                        && lines[0].equals(contract(k))
                        && lines[2].equals(selection(k))
                        && lines[4].equals(
                                receipt(k, r.commit(), valid(lines[3], HASH), r.hashes()))
                        && lines[5].equals(r.receipt()),
                "Cache conflict");
        String b = valid(lines[1], SHA);

        if (!sources.containsKey(b)) {
            Path tree = snapshot(Files.createTempDirectory(attempt, "source-"), root, b);
            sources.put(b, new AssetPins(tree));
        }

        require(sources.get(b).key(k.id()).equals(k.key()), "Source key");
        require(b.equals(builds.getOrDefault(k.id(), b)), "Build changed");
        builds.put(k.id(), b);
    }

    Path cache(Kind k) throws Exception {
        return state.resolve((verify || shadow ? "shadow-" : "cache-") + contract(k));
    }

    void requireCache(Kind k) throws Exception {
        require(
                Files.isRegularFile(cache(k), java.nio.file.LinkOption.NOFOLLOW_LINKS),
                "WAIT_CACHE " + k.id());
    }

    static boolean legacy(Kind k) {
        return Set.of(
                                "kernel-passion-6fed3e55",
                                "kernel-passion-x86_64-1de287fe",
                                "kernel-qinggan-11-x86_64-489741ea")
                        .contains(k.pinned())
                && k.pinned().startsWith(k.id() + "-")
                && !k.pinned().equals(k.tag())
                && k.files().equals(Set.of("Image", "development-kernel.json", "build.json"));
    }

    // These two pre-existing releases contain additional corresponding source files.
    // Require an independently reviewed, exhaustive name -> SHA256 inventory, including
    // every sidecar. Never infer a contract from a release listing or extend a new tag.
    static Map<String, String> historical(Kind k, Path inventory) throws Exception {
        if (k.pinned().equals(k.tag())
                || !Set.of("kernel-qinggan-11-ee991bb5", "uncrustify-0.83.0-405b19fa")
                        .contains(k.pinned())) {
            return Map.of();
        }

        var hashes = new TreeMap<String, String>();
        var reviewed = map(field(AssetPins.read(inventory), "historical", k.pinned()));

        for (var entry : reviewed.entrySet()) {
            hashes.put(name((String) entry.getKey()), valid((String) entry.getValue(), HASH));
        }

        require(
                hashes.entrySet().containsAll(k.pins().entrySet())
                        && hashes.keySet().containsAll(k.files()),
                "Historical pins");

        if (k.pinned().equals("kernel-qinggan-11-ee991bb5")) {
            require(
                    k.id().equals("kernel-qinggan-11")
                            && hashes.size() == 5
                            && !hashes.containsKey(SUMS),
                    "Historical kernel sources");
        } else {
            var binaries = new TreeMap<>(hashes);
            binaries.keySet().retainAll(k.files());
            var payload = new TreeMap<>(hashes);
            String sumsHash = payload.remove(SUMS);
            require(
                    k.id().equals("uncrustify")
                            && payload.size() > binaries.size()
                            && (hash(sums(binaries)).equals(sumsHash)
                                    || hash(sums(payload)).equals(sumsHash)),
                    "Historical formatter sources");
        }

        return hashes;
    }

    void baseline(Kind k, Remote r) throws Exception {
        var reviewed = historical(k, state.resolve("inventory.json"));
        var extent = new TreeSet<>(k.files());

        if (!reviewed.isEmpty()) {
            require(reviewed.equals(r.hashes()), "Historical sidecar drift");
            extent.addAll(reviewed.keySet());
        } else if (legacy(k)) {
            require(!r.hashes().containsKey(SUMS), "Unexpected historical manifest");
        } else {
            extent.add(SUMS);
            var payload = new TreeMap<>(r.hashes());
            payload.remove(SUMS);
            require(hash(sums(payload)).equals(r.hashes().get(SUMS)), "Invalid checksums");
        }

        require(
                r.tag().equals(k.pinned())
                        && extent.equals(r.hashes().keySet())
                        && extent.equals(r.assets().keySet()),
                "Historical extent");
        require(
                !r.draft() && r.hashes().entrySet().containsAll(k.pins().entrySet()),
                "Pinned bytes missing or changed");
    }

    static Map<String, String> downloaded(Kind k, Path dir, Path inventory) throws Exception {
        var reviewed = historical(k, inventory);

        if (!reviewed.isEmpty()) {
            require(manifest(dir, reviewed.keySet()).equals(reviewed), "Historical download drift");

            return reviewed;
        }

        if (legacy(k)) {
            return manifest(dir, k.files());
        }

        return expected(k, dir);
    }

    void preflight(Kind k) throws Exception {
        Target target = lookup(k.tag());
        boolean same = k.tag().equals(k.pinned());
        Target pinned = same ? target : lookup(k.pinned());

        if (!target.commit().isEmpty()) {
            if (target.release() == null) {
                require(
                        target.commit().equals(sha)
                                && read(job.resolve("tag-" + k.tag())).equals(sha),
                        "Orphan tag");
            } else {
                checkNotes(k, target, target.commit());
                boolean draft = text(target.release(), "draft").equals("true");

                if (draft) {
                    require(
                            target.commit().equals(sha)
                                    && read(job.resolve("draft-" + k.tag()))
                                            .equals(id(target.release())),
                            "Foreign draft");
                }

                var names = new TreeSet<>(k.files());
                names.add(SUMS);
                var remote = inspect(k.tag(), target, false);
                require(
                        names.containsAll(remote.assets().keySet())
                                && (draft || names.equals(remote.assets().keySet())),
                        "Target set");
            }
        }

        if (pinned.release() == null || text(pinned.release(), "draft").equals("true")) {
            require(same && !Files.exists(cache(k)), "Missing pinned release");

            return;
        }

        Remote r = inspect(k.pinned(), pinned, true);
        baseline(k, r);

        known.put(k.id(), r);

        if (!same) {
            String proof = hash(r.receipt() + "\n" + text(pinned.release(), "body"));
            record(job.resolve("observed-" + k.pinned()), proof + "\n" + r.receipt());
            require(
                    read(state.resolve("baseline-" + k.pinned())).equals(proof),
                    "Unapproved historical release");
        }

        if ((!verify || shadow) && Files.exists(cache(k))) {
            cached(k, r);

            if (same) {
                checkNotes(k, pinned, builds.get(k.id()));
            }

            hits.add(k.id());
        }
    }

    Path invoke(Kind k, boolean repeat, boolean mac, Path nativeTree) throws Exception {
        return exchange(k, repeat, mac, nativeTree, null);
    }

    void stage(Path request, Kind k, Path nativeTree, Remote replay) throws Exception {
        Path source = attempt.resolve("source.pack");

        if (!Files.exists(source)) {
            pack(root, sha, source);
        }

        Files.createLink(request.resolve("source.pack"), source);

        if (replay != null) {
            Files.copy(root.resolve(AssetPins.TOOLCHAIN), request.resolve("pins.json"));

            if (k.host() && !sha.equals(replay.commit())) {
                pack(root, replay.commit(), request.resolve("archive.pack"));
            }
        }

        if (nativeTree != null) {
            for (Path f : files(nativeTree)) {
                Path target =
                        child(
                                request.resolve(replay == null ? "native" : "download"),
                                nativeTree.relativize(f).toString());
                Files.createDirectories(target.getParent());
                Files.createLink(target, f);
            }
        }
    }

    Process connect(Kind k, boolean repeat, boolean mac) throws Exception {
        return command(
                        root,
                        "ssh",
                        "-T",
                        "-a",
                        "-x",
                        "-oBatchMode=yes",
                        "-oClearAllForwardings=yes",
                        "-oStrictHostKeyChecking=yes",
                        "-oConnectTimeout=20",
                        "-oServerAliveInterval=30",
                        "-oServerAliveCountMax=3",
                        mac ? "voyemu-assets-mac" : "voyemu-assets-linux",
                        "trusted-assets-v2",
                        k.id(),
                        repeat ? "b" : "a")
                .start();
    }

    Path exchange(Kind k, boolean repeat, boolean mac, Path nativeTree, Remote replay)
            throws Exception {
        require(!shadow && !cacheOnly, "Read-only audit cannot stage a worker");
        Path request = Files.createTempDirectory(attempt, "request-"),
                received = Files.createTempDirectory(attempt, "result-");

        stage(request, k, nativeTree, replay);
        var p = connect(k, repeat, mac);

        try (var pool = Executors.newVirtualThreadPerTaskExecutor()) {
            var exchange =
                    pool.submit(() -> {
                        try (var out =
                                new DataOutputStream(
                                        new BufferedOutputStream(p.getOutputStream()))) {
                            out.writeUTF(sha);
                            out.writeUTF(k.id());
                            out.writeUTF(k.key());
                            out.writeBoolean(repeat);
                            out.writeUTF(inputs);
                            out.writeUTF(replay == null ? "build" : valid(replay.commit(), SHA));
                            send(out, request);
                        }

                        try (var in =
                                new DataInputStream(new BufferedInputStream(p.getInputStream()))) {
                            require(in.readUTF().equals(k.key()), "Worker key");
                            receive(in, received);
                            require(in.read() == -1, "Worker trailing bytes");
                        }

                        return 0;
                    });

            try {
                exchange.get(6, TimeUnit.HOURS);
                finish(p, "executor");
            } finally {
                if (p.isAlive()) {
                    p.destroyForcibly();
                }
            }
        }

        return received;
    }

    Path copy(Kind k, boolean repeat, Path windows) throws Exception {
        Path payload = k.id().equals(MAC) ? invoke(k, repeat, true, null) : windows;
        Path result = invoke(k, repeat, false, payload);
        var hashes = manifest(result, k.files());

        if (k.host()) {
            var facts = AssetPins.read(result.resolve("build.json"));
            AssetHost.provenance(AssetPins.read(state.resolve("inventory.json")), k.id(), facts);
            require(
                    text(facts, "schema").equals("1")
                            && text(facts, "commit").equals(sha)
                            && text(facts, "asset").equals(k.id() + ".zip")
                            && text(facts, "sha256").equals(hashes.get(k.id() + ".zip")),
                    "Build facts");
        }

        record(attempt.resolve(k.id() + (repeat ? "-B" : "-A")), sums(hashes));

        return result;
    }

    void build(Kind k) throws Exception {
        if (hits.contains(k.id())) {
            return;
        }

        require(!shadow && !cacheOnly, "WAIT_CACHE " + k.id());

        if (verify && k.id().equals(WINDOWS)) {
            // A shadow audit can verify a public payload but cannot start a hosted build.
            var existing = known.get(k.id());
            require(existing != null, "No published Windows payload for shadow audit");
            builds.put(k.id(), k.tag().equals(k.pinned()) ? existing.commit() : sha);
            System.out.println("Windows public replay only; no hosted rebuild");

            return;
        }

        List<Path> nativeTrees = k.id().equals(WINDOWS) ? windows(k) : Arrays.asList(null, null);
        Path a = copy(k, false, nativeTrees.getFirst()), b = copy(k, true, nativeTrees.getLast());
        compare(k, a, b);
        builds.putIfAbsent(k.id(), sha);
        boolean changed = !pins.differing(k.id(), a).isEmpty();
        require(!verify || !changed, "Verify: pin mismatch");

        if (changed) {
            require(!k.pinned().equals(k.tag()), "Same key produced different bytes");
            pins.write(k.id(), a, k.tag());
        }

        require(
                pins.differing(k.id(), a).isEmpty()
                        && pins.release(k.id()).equals(changed ? k.tag() : k.pinned()),
                "Pin validation");

        if (verify) {
            if (k.tag().equals(k.pinned())) {
                var r = known.get(k.id());
                require(r != null, "Unpublished target");
                builds.put(k.id(), r.commit());
            }

            return;
        }

        prepareTarget(k, a, changed);
    }

    void prepareTarget(Kind k, Path a, boolean changed) throws Exception {
        if (changed || k.tag().equals(k.pinned()) || !lookup(k.tag()).commit().isEmpty()) {

            var hashes = manifest(a, k.files());
            String checked = sums(hashes);

            for (String side : List.of("-A", "-B")) {
                require(
                        read(attempt.resolve(k.id() + side)).equals(checked.strip()),
                        "Candidate changed after comparison");
            }

            Files.writeString(a.resolve(SUMS), checked, StandardOpenOption.CREATE_NEW);
            hashes.put(SUMS, digest(a.resolve(SUMS)));
            seal(k, a, hashes);
            Target t = lookup(k.tag());

            if (t.release() != null) {
                checkNotes(k, t, sha);
                Remote r = inspect(k.tag(), t, true);
                checkHashes(r, hashes, r.draft());
            }

            if (changed || k.tag().equals(k.pinned())) {
                outputs.put(k.id(), a);
            }
        }
    }

    static Map<String, String> expected(Kind k, Path dir) throws Exception {
        var files = new TreeSet<>(k.files());

        files.add(SUMS);
        var hashes = manifest(dir, files);
        var check = new TreeMap<>(hashes);
        check.remove(SUMS);
        require(hash(sums(check)).equals(hashes.get(SUMS)), "Bad sums");

        return hashes;
    }

    void recheck(List<Kind> group) throws Exception {
        for (Kind k : group) {
            Remote r = known.get(k.id());
            Target target = lookup(r.tag());
            Path downloaded = Files.createTempDirectory(attempt, "public-");
            Remote fresh = download(r.tag(), target, true, downloaded);
            require(r.equals(fresh) && !fresh.draft(), "Readback differs");
            var updated = kind(root, pins, k.id());
            require(updated.pinned().equals(r.tag()), "Wrong pin URL");
            baseline(updated, fresh);

            if (!updated.tag().equals(updated.pinned())) {
                require(
                        read(state.resolve("baseline-" + fresh.tag()))
                                .equals(
                                        hash(
                                                fresh.receipt()
                                                        + "\n"
                                                        + text(target.release(), "body"))),
                        "Historical release drift");
            }

            if (shadow || cacheOnly) {
                requireCache(updated);
                hits.add(k.id());
            }

            if (hits.contains(k.id())) {
                require(
                        downloaded(updated, downloaded, state.resolve("inventory.json"))
                                .equals(fresh.hashes()),
                        "Cached bytes changed");
                cached(updated, fresh);
            } else {
                replay(updated, downloaded, fresh);
            }

            if (r.tag().equals(k.tag())) {
                checkNotes(k, target, builds.get(k.id()));
            }
        }
    }

    void replay(Kind k, Path downloaded, Remote remote) throws Exception {
        require(
                !remote.draft()
                        && remote.tag().equals(k.pinned())
                        && downloaded(k, downloaded, state.resolve("inventory.json"))
                                .equals(remote.hashes()),
                "Readback manifest");
        Path proof = exchange(k, false, false, downloaded, remote);
        manifest(proof, Set.of("receipt"));
        String receipt =
                receipt(
                        k,
                        remote.commit(),
                        digest(root.resolve(AssetPins.TOOLCHAIN)),
                        remote.hashes());
        require(read(proof.resolve("receipt")).equals(receipt), "Wrong installation receipt");
        record(attempt.resolve("installed-" + k.id()), receipt + "\n" + remote.receipt());
    }

    void validateTargets(List<Kind> group) throws Exception {
        for (Kind k : group) {
            if (outputs.containsKey(k.id())) {
                var frozen = expected(k, outputs.get(k.id()));
                seal(k, outputs.get(k.id()), frozen);
                var t = lookup(k.tag());

                if (t.release() != null) {
                    checkNotes(k, t, sha);
                    Remote r = inspect(k.tag(), t, true);
                    checkpoint(k, r, frozen);

                    if (r.draft()) {
                        require(
                                read(job.resolve("draft-" + k.tag())).equals(r.release()),
                                "Foreign draft");
                    }
                } else if (!t.commit().isEmpty()) {
                    require(
                            t.commit().equals(sha)
                                    && read(job.resolve("tag-" + k.tag())).equals(sha),
                            "Unowned tag");
                }
            } else {
                require(known.containsKey(k.id()), "Missing public release");
            }
        }
    }

    void audit(List<Kind> group) throws Exception {
        for (Kind k : group) {
            require(known.containsKey(k.id()), "Verify: unpublished");
        }

        recheck(group);

        if (verify && !shadow) {
            for (Kind k : group) {
                if (!hits.contains(k.id())) {
                    remember(k);
                }
            }
        }
    }

    String group(List<Kind> group, List<Kind> all) throws Exception {
        for (Kind k : group) {
            build(k);
        }

        for (Kind k : all) {
            require(k.key().equals(pins.key(k.id())), "Pin change would shift keys");
        }

        String diff = git(root, "diff", "--name-only");
        String tip = sha;

        if (!diff.isEmpty()) {
            String candidate = digest(root.resolve(AssetPins.TOOLCHAIN));
            require(!verify && diff.equals(AssetPins.TOOLCHAIN), "Unexpected change");
            git(root, "add", "--", AssetPins.TOOLCHAIN);
            git(root, "commit", "-q", "-m", "Pin dependency assets built from " + sha);
            tip = git(root, "rev-parse", "HEAD");
            require(
                    candidate.equals(digest(root.resolve(AssetPins.TOOLCHAIN)))
                            && git(root, "rev-parse", "HEAD^@").equals(sha)
                            && git(root, "diff", "--name-only", sha, tip)
                                    .equals(AssetPins.TOOLCHAIN),
                    "Unexpected parent or files");
        }

        clean(root, tip);
        record(attempt.resolve("verified-" + group.getFirst().id()), tip);

        if (verify) {
            audit(group);

            return sha;
        }

        publishGroup(group, tip);

        return tip;
    }

    void publishGroup(List<Kind> group, String tip) throws Exception {
        validateTargets(group);

        for (Kind k : group) {
            if (outputs.containsKey(k.id())) {
                seal(k, outputs.get(k.id()), expected(k, outputs.get(k.id())));
            }
        }

        recheck(group.stream().filter(k -> !outputs.containsKey(k.id())).toList());

        for (Kind k : group) {
            if (outputs.containsKey(k.id())) {
                Path dir = outputs.get(k.id());
                var remote = publish(k, dir, expected(k, dir));
                known.put(k.id(), remote);
            }
        }

        recheck(group.stream().filter(k -> outputs.containsKey(k.id())).toList());
        authority(sha);

        for (Kind k : group) {
            record(
                    job.resolve("finished-" + k.id()),
                    builds.get(k.id()) + "\n" + known.get(k.id()).receipt());
        }

        if (!tip.equals(sha)) {
            sendPins(tip, group);
        }

        for (Kind k : group) {
            if (!hits.contains(k.id())) {
                remember(k);
            }
        }
    }

    void sendPins(String tip, List<Kind> group) throws Exception {
        for (Kind k : group) {
            var r = known.get(k.id());
            var target = lookup(r.tag());
            require(
                    r.equals(inspect(r.tag(), target, true)) && !r.draft(),
                    "Release changed after installation");
        }

        guard(sha);

        for (Kind k : group) {
            record(
                    job.resolve("pin-proof-" + k.id()),
                    builds.get(k.id()) + "\n" + known.get(k.id()).receipt());
        }

        once("pin-intent", tip);
        push(tip, MAIN, sha);
        once("pin-confirmed", tip + " " + attempt.getFileName());
        authority(tip);
        remotePins(tip, root);
        recheck(group);
        once("pin", tip);
    }

    void remotePins(String tip, Path tree) throws Exception {
        Path downloaded = attempt.resolve("remote-pins-" + tip);

        file(
                command(
                        root,
                        "gh",
                        "api",
                        "--hostname",
                        "github.com",
                        "-H",
                        "Accept: application/vnd.github.raw+json",
                        V + "/contents/" + AssetPins.TOOLCHAIN + "?ref=" + tip),
                downloaded);
        require(
                Files.mismatch(downloaded, tree.resolve(AssetPins.TOOLCHAIN)) == -1,
                "Remote pins differ");
    }

    void cycle(List<Kind> all) throws Exception {
        StringBuilder plan = new StringBuilder(sha);

        for (Kind k : all) {
            plan.append('\n')
                    .append(k.id())
                    .append(' ')
                    .append(contract(k))
                    .append(' ')
                    .append(k.key())
                    .append(' ')
                    .append(k.pinned());
        }

        if (Files.exists(job.resolve("plan"))) {
            require(read(job.resolve("plan")).equals(plan.toString()), "Changed plan");
        } else {
            once("plan", plan.toString());
        }

        var policy = AssetPins.read(state.resolve("inventory.json"));
        require(inputs.equals(digest(state.resolve("inventory.json"))), "Inventory mismatch");
        require(
                map(field(policy, "linux"))
                        .keySet()
                        .equals(new HashSet<>(all.stream().map(Kind::id).toList())),
                "Missing route");

        for (Kind k : all) {
            require(text(policy, "linux", k.id(), "key").equals(k.key()), "Input key not reviewed");

            if (k.id().equals(MAC)) {
                require(
                        text(policy, "macos", k.id(), "key").equals(k.key()),
                        "Mac key not reviewed");
            }

            if (!verify) {
                require(
                        text(policy, "linux", k.id(), "distribution").equals("approved"),
                        "Source/license review missing");
            }

            preflight(k);
        }

        if (shadow) {
            require(hits.size() == all.size(), "Incomplete shadow cache");
            audit(all);
            authority(sha);

            for (Kind k : all) {
                record(
                        job.resolve("finished-" + k.id()),
                        builds.get(k.id()) + "\n" + known.get(k.id()).receipt());
            }

            record(job.resolve("DONE"), sha);
            System.out.println("Verified shadow " + sha);

            return;
        }

        var own = all.stream().filter(k -> !k.id().equals(WINDOWS)).toList();
        var win = all.stream().filter(k -> k.id().equals(WINDOWS)).toList();
        require(win.size() == 1 && !own.isEmpty(), "Incomplete plan");
        String tip = group(own, all);
        record(job.resolve("own"), tip);

        if (!tip.equals(sha)) {
            record(job.resolve("WAIT_WINDOWS"), tip);
            require(
                    read(job.resolve("pin")).equals(tip)
                            && git(root, "rev-parse", "HEAD^@").equals(sha),
                    "Unconfirmed parent");
            Path child = Files.createDirectories(state.resolve(tip));
            String approval =
                    tip
                            + " "
                            + git(root, "rev-parse", "HEAD^{tree}")
                            + " "
                            + read(state.resolve("policy"))
                            + " "
                            + inputs;
            Path childTree = snapshot(Files.createTempDirectory(child, "attempt-"), root, tip);
            configurePush(childTree);
            var next = new TrustedAssets(state, child, childTree, tip, false, inputs);
            next.approved = approved;
            next.policyId = policyId;
            next.once("parent", approved);
            next.once("READY", approval);
            next.cycle(plan(childTree));
            record(job.resolve("DONE"), read(child.resolve("DONE")));

            return;
        }

        record(job.resolve("WAIT_WINDOWS"), sha);
        tip = group(win, all);
        authority(tip);
        record(job.resolve("DONE"), tip);
        System.out.println("Verified " + tip);
    }

    static String mode(String value) {
        return valid(value, "plan|push-main|accept-main|resume|verify|shadow|baseline");
    }

    static void localOnly() {
        for (String e :
                List.of(
                        "CI",
                        "GITHUB_ACTIONS",
                        "GITHUB_EVENT_NAME",
                        "SSH_CONNECTION",
                        "GIT_DIR",
                        "GIT_WORK_TREE",
                        "GIT_INDEX_FILE",
                        "GIT_CONFIG_COUNT",
                        "GIT_CONFIG_PARAMETERS",
                        "GIT_OBJECT_DIRECTORY",
                        "GIT_ALTERNATE_OBJECT_DIRECTORIES")) {
            require(System.getenv(e) == null, "Local invocation only");
        }
    }

    public static void main(String[] args) throws Exception {
        localOnly();
        require(
                args.length == 2
                        && Runtime.version()
                                .equalsIgnoreOptional(Runtime.Version.parse("25.0.5+8")),
                "Expected MODE FULL_SHA on pinned JDK");
        String mode = mode(args[0]), sha = valid(args[1], SHA);
        boolean verify = mode.equals("verify") || mode.equals("shadow");
        Path state = Path.of(System.getProperty("user.home"), ".voyemu-assets");
        require(
                state.toRealPath().equals(state)
                        && Files.getPosixFilePermissions(state)
                                .equals(PosixFilePermissions.fromString("rwx------"))
                        && Files.getOwner(state)
                                .equals(Files.getOwner(Path.of(System.getProperty("user.home")))),
                "Private state required");

        try (var channel =
                        FileChannel.open(
                                state.resolve("lock"),
                                StandardOpenOption.WRITE,
                                StandardOpenOption.CREATE);
                var lock = channel.tryLock()) {
            require(lock != null, "Writer busy");

            if (mode.equals("resume")) {
                sha = origin(state, sha);
            }

            Path job =
                    verify || mode.equals("plan") || mode.equals("baseline")
                            ? Files.createTempDirectory(state, "check-")
                            : Files.createDirectories(state.resolve(sha));
            Path dir = Files.createTempDirectory(job, "attempt-");
            Path tree = snapshot(dir, HERE, sha);
            var all = plan(tree);

            for (Kind k : all) {
                System.out.println(k.id() + "\t" + k.key() + "\t" + k.pinned());
            }

            if (mode.equals("plan")) {
                return;
            }

            process(mode, sha, verify, state, job, tree, all);
        }
    }

    // A child tip need not exist in the operator's checkout. Always recover from S.
    static String origin(Path state, String requested) throws Exception {
        Path parent = state.resolve(requested).resolve("parent");

        if (!Files.exists(parent)) {
            return requested;
        }

        String source = valid(read(parent), SHA);
        require(
                !source.equals(requested)
                        && !Files.exists(state.resolve(source).resolve("parent"))
                        && read(state.resolve(source).resolve("pin")).equals(requested),
                "Unowned child");

        return source;
    }

    static void process(
            String mode,
            String sha,
            boolean verify,
            Path state,
            Path job,
            Path tree,
            List<Kind> all)
            throws Exception {
        var c =
                new TrustedAssets(
                        state, job, tree, sha, verify, valid(read(state.resolve("inputs")), HASH));
        String policy = valid(read(state.resolve("policy")), HASH);
        String approval =
                sha + " " + git(tree, "rev-parse", "HEAD^{tree}") + " " + policy + " " + c.inputs;

        AssetHost.publisher(state, c.inputs, policy);
        c.policyId = policy;
        c.shadow = mode.equals("shadow");
        c.cacheOnly = mode.equals("resume");
        c.readOnly = verify || mode.equals("baseline") || c.cacheOnly;

        require(read(state.resolve("approved-" + sha)).equals(approval), "Not authorized");

        require(
                git(HERE, "remote", "get-url", "--push", "--all", "origin").equals(ORIGIN)
                        && run(new ProcessBuilder(
                                        "git", "remote", "get-url", "--push", "--all", "origin"))
                                .equals(ORIGIN),
                "Unexpected push destination");

        if (mode.equals("baseline")) {
            c.authority(sha);

            for (Kind k : all) {
                var t = c.lookup(k.pinned());

                if (t.release() == null && k.tag().equals(k.pinned())) {
                    continue;
                }

                var r = c.inspect(k.pinned(), t, true);
                c.baseline(k, r);
                String proof = hash(r.receipt() + "\n" + text(t.release(), "body"));
                record(job.resolve("observed-" + k.pinned()), proof + "\n" + r.receipt());
            }

            System.out.println(job);

            return;
        }

        if (!c.readOnly) {
            configurePush(tree);
        }

        require(digest(state.resolve("inventory.json")).equals(c.inputs), "Unapproved inventory");
        require(
                git(HERE, "rev-parse", "--is-shallow-repository").equals("false"),
                "Full source history required");
        c.start(mode, approval, all);
    }

    void start(String mode, String approval, List<Kind> all) throws Exception {
        if (mode.equals("shadow")) {
            require(verify, "Shadow verification only");
            shadow = true;
            readOnly = true;

            for (Kind k : all) {
                requireCache(k);
            }
        }

        String old = mainRef();

        if (mode.equals("push-main")) {
            require(localTip().equals(sha) && !old.equals(sha), "Wrong local main");
            git(root, "merge-base", "--is-ancestor", old, sha);
            guard(old);
            once("push-intent", old + " " + approval);
            push(sha, MAIN, old);
            // Persist a positive porcelain result before contacting the publisher again.
            once("push-confirmed", old + " " + approval);
        }

        if (mode.equals("resume") && Files.exists(job.resolve("pin-confirmed"))) {
            require(read(job.resolve("READY")).equals(approval), "Unapproved recovery");
            recoverPin(old, all);

            return;
        }

        authority(sha);

        if (mode.equals("resume")) {
            Path ready = job.resolve("READY");

            if (!Files.exists(ready)) {
                String intent = read(job.resolve("push-intent"));
                require(
                        intent.equals(read(job.resolve("push-confirmed")))
                                && intent.matches(
                                        SHA + " " + java.util.regex.Pattern.quote(approval)),
                        "Unconfirmed push");
                once("READY", approval);
            }

            require(read(ready).equals(approval), "Wrong approved job");
        } else {
            if (mode.equals("accept-main") && Files.exists(job.resolve("push-intent"))) {
                require(
                        read(state.resolve("reconcile-" + sha)).equals(approval),
                        "Explicit reconciliation required");
            }

            once("READY", approval);
        }

        if (Files.exists(job.resolve("DONE"))) {
            require(read(job.resolve("DONE")).equals(sha), "Foreign completion");
            completed(all);

            return;
        }

        if (!verify) {
            guard(sha);
        }

        cycle(all);
    }

    void completed(List<Kind> kinds) throws Exception {
        cacheOnly = true;

        for (Kind k : kinds) {
            requireCache(k);
        }

        for (Kind k : kinds) {
            String[] proof = read(job.resolve("finished-" + k.id())).split("\n", 2);
            var remote = inspect(k.pinned(), lookup(k.pinned()), true);
            require(
                    proof.length == 2 && proof[1].equals(remote.receipt()),
                    "Finished publication drift");
            builds.put(k.id(), valid(proof[0], SHA));
            known.put(k.id(), remote);
        }

        recheck(kinds);
        authority(sha);
    }

    TrustedAssets fork(Path nextJob, Path tree, String tip) throws Exception {
        var next = new TrustedAssets(state, nextJob, tree, tip, false, inputs);

        next.approved = approved;
        next.policyId = policyId;

        return next;
    }

    Path checkpointTree(String current) throws Exception {

        String[] saved = read(job.resolve("pin-confirmed")).split(" ");

        require(
                saved.length == 2 && valid(saved[0], SHA).equals(read(job.resolve("pin-intent"))),
                "Unrelated main");
        String head = current;
        current = saved[0];
        Path childJob = state.resolve(current);

        if (!head.equals(current)) {
            require(
                    approved.equals(sha)
                            && read(job.resolve("pin")).equals(current)
                            && read(childJob.resolve("parent")).equals(sha)
                            && read(childJob.resolve("pin-intent")).equals(head)
                            && read(childJob.resolve("pin-confirmed"))
                                    .matches(head + " attempt-[0-9]+"),
                    "Unrelated main");
        }

        for (String key : List.of("pin", "DONE")) {
            if (Files.exists(job.resolve(key))) {
                require(
                        read(job.resolve(key)).equals(key.equals("pin") ? current : head),
                        "Foreign checkpoint");
            }
        }

        authority(head);
        Path previous = job.resolve(valid(saved[1], "attempt-[0-9]+")).resolve("tree");
        require(
                previous.toRealPath().equals(previous)
                        && git(previous, "rev-parse", "HEAD").equals(current)
                        && git(previous, "rev-parse", "HEAD^@").equals(sha)
                        && git(previous, "diff", "--name-only", sha, current)
                                .equals(AssetPins.TOOLCHAIN),
                "Wrong pin ancestry");
        var tree = snapshot(Files.createTempDirectory(job, "attempt-"), previous, current);
        remotePins(current, tree);

        return tree;
    }

    void recoverPin(String head, List<Kind> all) throws Exception {
        cacheOnly |= Files.exists(job.resolve("DONE"));

        if (cacheOnly) {
            for (Kind k : all) {
                requireCache(k);
            }
        }

        Path tree = checkpointTree(head);
        String current = git(tree, "rev-parse", "HEAD");
        var updated = fork(job, tree, current);
        updated.cacheOnly = cacheOnly;
        updated.readOnly = readOnly;
        var group = new java.util.ArrayList<Kind>();

        for (Kind k : all) {
            Kind after = kind(tree, updated.pins, k.id());
            require(after.key().equals(k.key()), "Pin changed key");
            Path proof = job.resolve("pin-proof-" + k.id());

            if (!Files.exists(proof)) {
                require(after.equals(k), "Unjournaled pin");
                continue;
            }

            String[] verified = read(proof).split("\n", 2);
            var remote = inspect(after.pinned(), lookup(after.pinned()), true);
            require(
                    verified.length == 2 && verified[1].equals(remote.receipt()) && !remote.draft(),
                    "Publication drift");
            updated.known.put(k.id(), remote);
            updated.builds.put(k.id(), valid(verified[0], SHA));
            group.add(after);
        }

        boolean windows = group.size() == 1 && group.getFirst().id().equals(WINDOWS);
        require(
                windows
                        || (group.size() == 14
                                && group.stream().noneMatch(k -> k.id().equals(WINDOWS))),
                "Incomplete checkpoint");
        require(approved.equals(sha) || windows, "Unexpected chain");
        updated.recheck(group);
        authority(head);
        record(job.resolve("pin"), current);

        for (Kind k : group) {
            if (!updated.hits.contains(k.id())) {
                updated.remember(k);
            }
        }

        if (windows) {
            require(current.equals(head), "Unexpected Windows descendant");
            updated.completed(plan(tree).stream().filter(k -> !k.id().equals(WINDOWS)).toList());
            record(job.resolve("DONE"), current);

            return;
        }

        resumeChild(tree, current, head);
    }

    void resumeChild(Path tree, String current, String head) throws Exception {
        Path child = Files.createDirectories(state.resolve(current));
        String approval =
                current
                        + " "
                        + git(tree, "rev-parse", "HEAD^{tree}")
                        + " "
                        + policyId
                        + " "
                        + inputs;

        for (var entry : Map.of("parent", approved, "READY", approval).entrySet()) {
            Path path = child.resolve(entry.getKey());

            if (Files.exists(path)) {
                require(read(path).equals(entry.getValue()), "Foreign child");
            } else {
                require(
                        head.equals(current) && !Files.exists(job.resolve("DONE")),
                        "Missing child checkpoint");
                record(path, entry.getValue());
            }
        }

        var copy = snapshot(Files.createTempDirectory(child, "attempt-"), tree, current);

        if (!Files.exists(child.resolve("pin-confirmed")) && !Files.exists(child.resolve("DONE"))) {
            require(!cacheOnly, "Incomplete child: cache-only recovery");
            configurePush(copy);
        }

        var next = fork(child, copy, current);
        next.approved = approved;
        next.policyId = policyId;
        next.cacheOnly = cacheOnly;
        next.readOnly = readOnly;
        next.start("resume", approval, plan(copy));
        record(job.resolve("DONE"), read(child.resolve("DONE")));
    }

    String localTip() throws Exception {
        return git(HERE, "rev-parse", "refs/heads/main");
    }

    static void configurePush(Path tree) throws Exception {
        run(
                tree,
                System.getProperty("java.home") + "/bin/java",
                "src/dev/checks/CheckReleaseVersion.java",
                ".");
        require(
                Files.isExecutable(tree.resolve("src/dev/git-hooks/pre-push")),
                "No independent hook");
        Files.createDirectory(tree.resolve(".local"));
        Files.createSymbolicLink(
                tree.resolve(".local/toolchains"), HERE.resolve(".local/toolchains").toRealPath());
        git(tree, "config", "core.hooksPath", "src/dev/git-hooks");

        for (String key : List.of("user.name", "user.email")) {
            git(tree, "config", key, runIdentity(key));
        }
    }

    static String runIdentity(String key) throws Exception {
        var p = new ProcessBuilder("git", "config", "--get", key).directory(HERE.toFile());

        return valid(run(p), "[^\\p{Cntrl}]{1,200}");
    }
}

import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Instant;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

@SuppressWarnings("DefaultPackage")
class WindowsNative extends AssetRegistry {
    static final String ACTIONS = V + "/actions",
            WORKFLOW = "assets-windows.yml",
            WORKFLOWS = ACTIONS + "/workflows/" + WORKFLOW;

    WindowsNative(Path state, Path job, Path root, String sha) {
        super(state, job, root, sha);
    }

    static void checkRun(Object run, String workflow, String actor, String request, String sha) {
        require(
                text(run, "event").equals("workflow_dispatch")
                        && text(run, "head_sha").equals(sha)
                        && text(run, "head_branch").equals("main")
                        && text(run, "run_attempt").equals("1")
                        && text(run, "display_title").equals("native-" + request)
                        && text(run, "path").equals(".github/workflows/" + WORKFLOW)
                        && text(run, "workflow_id").equals(workflow)
                        && text(run, "actor", "login").equals(actor)
                        && text(run, "triggering_actor", "login").equals(actor)
                        && text(run, "repository", "full_name").equals(REPO)
                        && text(run, "head_repository", "full_name").equals(REPO),
                "Untrusted Windows run");
    }

    static void windowsTree(Path root, Path tree) throws Exception {
        Object backend =
                field(
                        AssetPins.read(root.resolve("src/app/qnx-host.json")),
                        "windows_file_backend");
        Object runtime = field(backend, "verified_runtime");
        var pins = map(field(runtime, "files"));

        require(
                text(backend, "version").equals(text(runtime, "qnx_file_backend", "version"))
                        && text(runtime, "qnx_file_backend", "engine_sha256")
                                .equals(text(pins, "qemu-system-aarch64.exe", "sha256")),
                "Backend version");
        var list = files(tree);
        require(list.size() == pins.size(), "Windows runtime extent");

        for (Path p : list) {
            regular(p);
            String key = tree.relativize(p).toString();
            require(
                    Files.size(p) == Long.parseLong(text(pins, key, "bytes"))
                            && digest(p).equals(text(pins, key, "sha256")),
                    "Windows runtime mismatch");
        }
    }

    static void checkJob(Object j, String path, String sha, Set<String> jobs) {
        require(
                jobs.add(text(j, "name"))
                        && text(j, "conclusion").equals("success")
                        && field(j, "labels").equals(List.of("windows-2022"))
                        && text(j, "run_attempt").equals("1")
                        && text(j, "head_sha").equals(sha)
                        && path.endsWith("/" + text(j, "run_id")),
                "Windows job");
    }

    static void checkArtifact(Object a, String path, String sha, Set<String> ids) {
        String aid = id(a), name = text(a, "name");

        require(
                ids.add(aid)
                        && text(a, "expired").equals("false")
                        && Instant.parse(text(a, "expires_at")).isAfter(Instant.now())
                        && text(a, "workflow_run", "head_sha").equals(sha)
                        && path.endsWith("/" + id(field(a, "workflow_run")))
                        && text(a, "workflow_run", "repository_id")
                                .equals(text(a, "workflow_run", "head_repository_id"))
                        && name.matches(WINDOWS + "-(asset|repeat)-tree"),
                "Untrusted artifact");
    }

    List<Path> windows(Kind kind) throws Exception {
        require(!readOnly, "No dispatch in read-only mode");
        authority(sha);
        String workflow = id(get(WORKFLOWS)), actor = text(get("user"), "login");
        Path intent = job.resolve("windows-request");

        if (!Files.exists(intent)) {
            var policy = AssetPins.read(state.resolve("inventory.json"));
            AssetHost.windows(policy, text(policy, "hosts", "windows", "facts"));
            String nonce = UUID.randomUUID().toString().replace("-", "");
            guard(sha);
            once("windows-request", nonce);
            change(
                    "POST",
                    WORKFLOWS + "/dispatches",
                    Map.of(
                            "ref",
                            "main",
                            "inputs",
                            Map.of(
                                    "request",
                                    nonce,
                                    "expected",
                                    sha,
                                    "key",
                                    kind.key(),
                                    "host",
                                    hash(
                                            text(
                                                    AssetPins.read(state.resolve("inventory.json")),
                                                    "hosts",
                                                    "windows",
                                                    "facts")))));
        }

        String nonce = valid(read(intent), "[0-9a-f]{32}");
        String path = null;
        long until = System.nanoTime() + java.time.Duration.ofMinutes(200).toNanos();

        while (true) {
            require(System.nanoTime() < until, "WAIT_WINDOWS");

            if (path == null) {
                for (Object r :
                        pages(
                                WORKFLOWS + "/runs?head_sha=" + sha + "&event=workflow_dispatch",
                                "workflow_runs")) {
                    if (text(r, "display_title").equals("native-" + nonce)) {
                        require(path == null, "Repeated request");
                        path = ACTIONS + "/runs/" + id(r);
                    }
                }
            }

            if (path != null) {
                Object r = get(path);
                checkRun(r, workflow, actor, nonce, sha);

                if (text(r, "status").equals("completed")) {
                    require(text(r, "conclusion").equals("success"), "Windows failed");
                    break;
                }
            }

            Thread.sleep(30000);
        }

        var jobs = new HashSet<String>();

        for (Object j : pages(path + "/attempts/1/jobs", "jobs")) {
            checkJob(j, path, sha, jobs);
        }

        require(jobs.equals(Set.of("native-asset", "native-repeat")), "Wrong Windows jobs");
        var artifacts = new HashMap<String, Path>();
        var ids = new HashSet<String>();
        var proof = new StringBuilder(path);

        for (Object a : pages(path + "/artifacts", "artifacts")) {
            String aid = id(a), name = text(a, "name");
            checkArtifact(a, path, sha, ids);
            Path dir = Files.createTempDirectory(job, "win-"), zip = dir.resolve("native.zip");
            require(artifacts.put(name, dir) == null, "Duplicate tree");
            file(
                    command(
                            root,
                            "gh",
                            "api",
                            "--hostname",
                            "github.com",
                            ACTIONS + "/artifacts/" + aid + "/zip"),
                    zip);
            regular(zip);
            require(("sha256:" + digest(zip)).equals(text(a, "digest")), "Artifact digest");
            proof.append('\n').append(aid).append(' ').append(text(a, "digest"));
        }

        require(artifacts.size() == 2, "Missing hosted copy");
        checkRun(get(path), workflow, actor, nonce, sha);
        record(job.resolve("windows-proof"), proof.toString());

        return List.of(
                artifacts.get(WINDOWS + "-asset-tree"), artifacts.get(WINDOWS + "-repeat-tree"));
    }
}

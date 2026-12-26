import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

// Fixed SSH entry on a dedicated build account. No path in the command comes from a repository.
@SuppressWarnings("DefaultPackage")
public final class LinuxSandbox extends AssetProtocol {
    static void bind(List<String> args, Path src, String dest) throws Exception {
        require(src.toRealPath().equals(src) && Files.isDirectory(src), "Bad mount source");
        args.addAll(List.of("--ro-bind", src.toString(), dest));
    }

    // The second cache augments downloads/sources; it must not hide CMake archives from the first.
    static void mergedSources(List<String> args, Path common, Path extra, String target)
            throws Exception {
        var seen = new java.util.TreeMap<String, Path>();

        args.addAll(List.of("--tmpfs", target));

        for (Path dir : List.of(common, extra)) {
            require(dir.toRealPath().equals(dir), "Redirected cache");

            for (Path file : files(dir)) {
                regular(file);
                String key = dir.relativize(file).toString();
                require(child(dir, key).equals(file.toRealPath()), "Redirected blob");
                Path previous = seen.putIfAbsent(key, file);

                if (previous == null) {
                    args.addAll(List.of("--ro-bind", file.toString(), target + "/" + key));
                } else {
                    require(Files.mismatch(previous, file) == -1, "Conflicting inputs");
                }
            }
        }

        args.addAll(List.of("--remount-ro", target));
    }

    static void secondary(List<String> args, Path inputs, String target) throws Exception {
        Path cache = inputs.resolve("cache");
        var policy = AssetPins.read(inputs.resolve("policy/inventory.json"));

        for (String n : List.of("cache-manifest.tsv", "cache-receipt.txt")) {
            Path proof = cache.resolve(n);
            regular(proof);
            require(
                    digest(proof).equals(valid(text(policy, "cache", n), HASH)),
                    "Secondary cache receipt");
        }

        Path downloads = cache.resolve(".local/toolchains/downloads");
        bind(args, downloads, "/cache");
        mergedSources(
                args,
                inputs.resolve("tree/.local/toolchains/downloads/sources"),
                downloads.resolve("sources"),
                target + "downloads/sources");

        try (var paths = Files.list(downloads)) {
            for (Path dir : paths.toList()) {
                if (Files.isDirectory(dir)) {
                    String n = name(dir.getFileName().toString());

                    if (!n.equals("sources")) {
                        require(!n.equals("installed"), "Foreign installed tools");
                        bind(args, dir, target + "downloads/" + n);
                    }
                }
            }
        }
    }

    static List<String> commandLine(Path base, Path job, String kind, String side)
            throws Exception {
        String prefix = "/work/" + (side.equals("a") ? "a" : "repeat/deep/root") + "/.local/";
        var inputs = base.resolve("inputs");
        var source = inputs.resolve("tree/.local");
        boolean secondary = kind.equals("android-native") || kind.startsWith("kernel-");
        var tools = source.resolve("toolchains");
        String target = prefix + "toolchains/";
        var args =
                new ArrayList<>(
                        List.of(
                                "/usr/bin/ionice",
                                "-c3",
                                "/usr/bin/nice",
                                "-n",
                                "19",
                                "/usr/bin/bwrap",
                                "--unshare-all",
                                "--die-with-parent",
                                "--new-session",
                                "--clearenv",
                                "--ro-bind",
                                "/usr",
                                "/usr",
                                "--symlink",
                                "usr/bin",
                                "/bin",
                                "--symlink",
                                "usr/sbin",
                                "/sbin",
                                "--symlink",
                                "usr/lib",
                                "/lib",
                                "--symlink",
                                "usr/lib64",
                                "/lib64",
                                "--proc",
                                "/proc",
                                "--tmpfs",
                                "/tmp",
                                "--dev",
                                "/dev",
                                "--bind",
                                job.toString(),
                                "/work",
                                "--chdir",
                                "/work",
                                "--dir",
                                "/work/tmp",
                                "--dir",
                                "/work/home"));

        bind(args, base.resolve("classes"), "/controller");
        bind(args, inputs.resolve("policy"), "/work/inputs");

        for (String n :
                List.of(
                        "jdk-25.0.5+8",
                        "cmake-3.31.10",
                        "ninja-1.13.1",
                        "zig-0.15.2",
                        "7zip-26.06")) {
            bind(args, tools.resolve(n), target + n);
        }

        if (secondary) {
            secondary(args, inputs, target);
        } else {
            bind(args, tools.resolve("downloads/sources"), target + "downloads/sources");
        }

        bind(args, tools.resolve("downloads/installed"), target + "downloads/installed");

        if (kind.startsWith("qnx-host-")) {
            bind(args, tools.resolve("downloads/qnx-host"), target + "downloads/qnx-host");

            if (kind.equals(LINUX)) {
                bind(
                        args,
                        tools.resolve("downloads/qnx-host"),
                        prefix + "build/" + kind + "/export/.local/toolchains/downloads/qnx-host");
            }
        }

        if (kind.equals("android-java") || kind.equals("java-helper")) {
            for (String n : List.of("java/libraries", "java-sdk")) {
                bind(args, tools.resolve(n), target + n);
            }
        }

        if (kind.equals("java-runtime")) {
            bind(
                    args,
                    source.resolve("build/java-runtime/downloads"),
                    prefix + "build/java-runtime/downloads");
        }

        String jdk = target + "jdk-25.0.5+8";
        String path =
                jdk
                        + "/bin:"
                        + target
                        + "cmake-3.31.10/bin:"
                        + target
                        + "ninja-1.13.1:"
                        + target
                        + "zig-0.15.2:"
                        + target
                        + "7zip-26.06:/usr/bin:/usr/sbin:/bin:/sbin";
        args.addAll(
                List.of(
                        "--setenv",
                        "PATH",
                        path,
                        "--setenv",
                        "HOME",
                        "/work/home",
                        "--setenv",
                        "TMPDIR",
                        "/work/tmp",
                        "--setenv",
                        "JAVA_HOME",
                        jdk,
                        "--setenv",
                        "LC_ALL",
                        "C.UTF-8",
                        jdk + "/bin/java",
                        "-Djava.io.tmpdir=/work/tmp",
                        "-cp",
                        "/controller",
                        "AssetWorker"));

        return args;
    }

    public static void main(String[] args) throws Exception {
        String request =
                valid(System.getenv("SSH_ORIGINAL_COMMAND"), "trusted-assets-v2 [a-z0-9_-]+ [ab]");
        String[] fields = request.split(" ");
        Path base = HERE.toRealPath();

        require(
                System.getenv("SSH_AUTH_SOCK") == null
                        && System.getProperty("os.name").equals("Linux"),
                "Executor account");
        var inventory = AssetPins.read(base.resolve("inputs/policy/inventory.json"));
        field(inventory, "linux", fields[1]);
        Path job = Files.createTempDirectory(base.resolve("jobs"), "asset-");
        var pb = new ProcessBuilder(commandLine(base, job, fields[1], fields[2])).inheritIO();
        pb.environment().clear();
        var p = pb.start();

        try {
            require(
                    p.waitFor(350, java.util.concurrent.TimeUnit.MINUTES) && p.exitValue() == 0,
                    "Worker failed");
        } finally {
            if (p.isAlive()) {
                p.destroyForcibly();
            }
        }
    }
}

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

// Run only as a dedicated, unprivileged account with no owner data or signing identities.
@SuppressWarnings("DefaultPackage")
public final class MacSandbox extends AssetProtocol {
    static void cloneInput(Path base, Path src, Path dst) throws Exception {
        bindingSource(src);
        Files.createDirectories(dst.getParent());
        // Copy-on-write on the same APFS volume, never fall back to downloading missing inputs.
        require(
                Files.getFileStore(src).equals(Files.getFileStore(dst.getParent())),
                "Different volume");
        run(base, "/bin/cp", "-cR", src.toString(), dst.toString());
        run(base, "/bin/chmod", "-R", "a-w", dst.toString());
        AssetWorker.binding(dst);
    }

    static void bindingSource(Path path) throws Exception {
        require(path.toRealPath().equals(path) && Files.isDirectory(path), "Bad source");
    }

    static String profile(Path job, Path classes) {
        String profile =
                """
                (version 1)
                (allow default)
                (deny network*)
                (deny file-read* (require-all (require-not (subpath (param "JOB"))) (require-not (subpath (param "CLASSES"))) (require-not (subpath "/usr")) (require-not (subpath "/System")) (require-not (subpath "/Library/Developer/CommandLineTools")) (require-not (subpath "/bin")) (require-not (subpath "/sbin")) (require-not (subpath "/dev")) (require-not (subpath "/private/etc"))))
                (deny file-write* (require-all (require-not (subpath (param "JOB"))) (require-not (literal "/dev/null"))))
                (deny file-write* (subpath (param "POLICY")) (subpath (param "TOOLS")) (subpath (param "CACHE")))
                """;
        // dyld needs the root vnode. The JDK canonicalizes ancestors, not their contents.
        var rules = new StringBuilder(profile).append("(allow file-read* (literal \"/\"))\n");

        // The system Python shim resolves the CLT executable through these ancestors.
        for (Path start : List.of(job, classes, Path.of("/Library/Developer/CommandLineTools"))) {
            for (Path ancestor = start.getParent();
                    ancestor != null;
                    ancestor = ancestor.getParent()) {
                String path = valid(ancestor.toString(), "[/a-zA-Z0-9_ .+-]+");
                rules.append("(allow file-read-metadata (literal \"").append(path).append("\"))\n");
            }
        }

        return rules.toString();
    }

    public static void main(String[] args) throws Exception {
        String request =
                valid(System.getenv("SSH_ORIGINAL_COMMAND"), "trusted-assets-v2 " + MAC + " [ab]");

        require(
                System.getenv("SSH_AUTH_SOCK") == null
                        && System.getProperty("os.name").equals("Mac OS X"),
                "Wrong executor");
        Path base = HERE.toRealPath(),
                job = Files.createTempDirectory(base.resolve("jobs"), "asset-");
        Path root = job.resolve(request.endsWith(" a") ? "a" : "repeat/deep/root");
        Path inputs = base.resolve("inputs/tree/.local/toolchains"),
                tools = root.resolve(".local/toolchains");
        Files.createDirectory(job.resolve("home"));
        Path tmp = Files.createDirectory(job.resolve("tmp"));
        cloneInput(base, base.resolve("inputs/policy"), job.resolve("inputs"));

        for (String name :
                List.of(
                        "jdk-25.0.5+8",
                        "zig-0.15.2",
                        "cmake-3.31.10",
                        "ninja-1.13.1",
                        "downloads/sources",
                        "downloads/qnx-host")) {
            cloneInput(base, inputs.resolve(name), tools.resolve(name));
        }

        Path cache =
                root.resolve(
                        ".local/build/" + MAC + "/export/.local/toolchains/downloads/qnx-host");
        cloneInput(base, inputs.resolve("downloads/qnx-host"), cache);
        Path jdk = tools.resolve("jdk-25.0.5+8/Contents/Home");
        String path =
                jdk
                        + "/bin:"
                        + tools
                        + "/cmake-3.31.10/CMake.app/Contents/bin:"
                        + tools
                        + "/ninja-1.13.1:"
                        + tools
                        + "/zig-0.15.2:/usr/bin:/bin:/usr/sbin:/sbin";
        Path classes = base.resolve("classes");
        var pb =
                sandbox(
                        job,
                        classes,
                        tools,
                        cache,
                        jdk,
                        path,
                        List.of(
                                jdk + "/bin/java",
                                "-Djava.io.tmpdir=" + tmp,
                                "-cp",
                                classes.toString(),
                                "AssetWorker"));
        finish(pb.start(), "Mac executor");
    }

    static ProcessBuilder sandbox(
            Path job,
            Path classes,
            Path tools,
            Path cache,
            Path jdk,
            String path,
            List<String> command)
            throws Exception {
        Path tmp = job.resolve("tmp");
        var args =
                new java.util.ArrayList<>(
                        List.of(
                                "/usr/bin/nice",
                                "-n",
                                "19",
                                "/usr/bin/sandbox-exec",
                                "-D",
                                "CLASSES=" + classes,
                                "-D",
                                "POLICY=" + job.resolve("inputs"),
                                "-D",
                                "JOB=" + job,
                                "-D",
                                "TOOLS=" + tools,
                                "-D",
                                "CACHE=" + cache,
                                "-p",
                                profile(job, classes),
                                "/usr/bin/env",
                                "TMPDIR=" + tmp));

        args.addAll(command);
        var pb = new ProcessBuilder(args).directory(job.toFile()).inheritIO();
        pb.environment().clear();
        pb.environment()
                .putAll(
                        Map.of(
                                "PATH",
                                path,
                                "JAVA_HOME",
                                jdk.toString(),
                                "HOME",
                                job.resolve("home").toString(),
                                "TMPDIR",
                                tmp.toString(),
                                "__CF_USER_TEXT_ENCODING",
                                AssetHost.encoding(),
                                "DEVELOPER_DIR",
                                "/Library/Developer/CommandLineTools"));

        return pb;
    }
}

import static java.nio.file.LinkOption.NOFOLLOW_LINKS;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

/**
 * Host fixture for Free A11 display routing. Run with java Run.java
 * <hiboard|statusbar|rearscreen|rearscreen611|navigation> ROOT WORK JDK.
 */
class Run {
    public static void main(String[] args) throws Exception {
        if (args.length != 4
                || !List.of("hiboard", "statusbar", "rearscreen", "rearscreen611", "navigation")
                        .contains(args[0])) {
            throw new IllegalArgumentException(
                    "Arguments: <hiboard|statusbar|rearscreen|rearscreen611|navigation> ROOT WORK"
                            + " JDK");
        }

        boolean free611Rear = args[0].equals("rearscreen611");
        String variant = free611Rear ? "rearscreen" : args[0];
        Path root = Path.of(args[1]).toRealPath();
        Path work = newWorkDirectory(root, Path.of(args[2]).toAbsolutePath());
        Path jdkBin = Path.of(args[3]).toRealPath().resolve("bin");
        String executableSuffix = System.getProperty("os.name").startsWith("Windows") ? ".exe" : "";

        String routerName =
                switch (variant) {
                    case "navigation" -> "NavigationOwner";
                    case "hiboard" -> "HiboardRouter";
                    case "statusbar" -> "StatusBarRouter";
                    default -> "RearScreen";
                };
        String patch =
                switch (variant) {
                    case "navigation" -> "api30-navigation-owner";
                    case "hiboard" -> "api30-hiboard-routing";
                    case "statusbar" -> "systemui-routing";
                    default -> "api30-thirdscreen-rear";
                };
        String profile =
                variant.equals("navigation")
                        ? "common-qinggan-11"
                        : free611Rear
                                ? "free-11-chinese-20250710-6.11.1"
                                : "free-11-chinese-20260731-7.3.1";
        Path router =
                root.resolve("profiles")
                        .resolve(profile)
                        .resolve("patches")
                        .resolve(patch)
                        .resolve("src/com/voyemu/output/" + routerName + ".java");

        Path classes = Files.createDirectory(work.resolve("classes"));
        var compile =
                new ArrayList<>(
                        List.of(
                                jdkBin.resolve("javac" + executableSuffix).toString(),
                                "--release",
                                "25",
                                "-d",
                                classes.toString()));
        Path fixtures = root.resolve("src/prepare/test/java/display-routing/fixtures");
        boolean navigation = variant.equals("navigation");
        copyFixtures(fixtures.resolve("common"), work.resolve("fixtures"), compile, navigation);
        copyFixtures(fixtures.resolve(variant), work.resolve("fixtures"), compile, false);

        addRouter(compile, router, navigation);

        int javac = run(root, work, "javac", compile);
        int lifecycle =
                run(
                        root,
                        work,
                        "lifecycle",
                        List.of(
                                jdkBin.resolve("java" + executableSuffix).toString(),
                                "-cp",
                                classes.toString(),
                                "com.voyemu.output." + routerName + "HostTest"));
        String digest =
                HexFormat.of()
                        .formatHex(
                                MessageDigest.getInstance("SHA-256")
                                        .digest(Files.readAllBytes(router)));
        Files.writeString(
                work.resolve("result.json"),
                String.format(
                        Locale.ROOT,
                        """
                        {
                          "schema": 1,
                          "no_guest": true,
                          "router_sha256": "%s",
                          "tests": [
                            {
                              "name": "javac",
                              "exit": %d
                            },
                            {
                              "name": "lifecycle",
                              "exit": %d
                            }
                          ]
                        }
                        """,
                        digest,
                        javac,
                        lifecycle));
    }

    private static void addRouter(List<String> compile, Path router, boolean navigation) {
        if (navigation) {
            compile.add(router.resolveSibling("ActivitySnapshot.java").toString());
        }

        compile.add(router.toString());
    }

    private static Path newWorkDirectory(Path root, Path requested) throws IOException {
        Path work = requested.getRoot();

        for (Path part : requested) {
            // Resolve existing components before handling ".." and missing descendants.
            Path next = work.resolve(part).normalize();
            work = Files.notExists(next, NOFOLLOW_LINKS) ? next : next.toRealPath();
        }

        String selected = System.getenv("VOYEMU_WORK_DIR");
        Path jobs = root.resolve(".local/work/tmp");

        if (selected != null && !selected.isEmpty()) {
            Path workspace = Path.of(selected);

            if (!workspace.isAbsolute()
                    || workspace.getParent() == null
                    || workspace.equals(root)
                    || workspace.equals(jobs.getParent())
                    || !workspace.equals(workspace.toRealPath())) {
                throw new IllegalArgumentException("Expected an absolute private VOYEMU_WORK_DIR");
            }

            jobs = workspace.resolve("tmp");
        }

        for (Path part = jobs; part != null; part = part.getParent()) {
            if (Files.isSymbolicLink(part)) {
                throw new IllegalArgumentException("Linked test directory: " + part);
            }
        }

        if (!work.startsWith(jobs) || work.equals(jobs) || !Files.notExists(work, NOFOLLOW_LINKS)) {
            throw new IllegalArgumentException(
                    "WORK must be a new directory inside " + jobs + ": " + requested);
        }

        Files.createDirectories(work.getParent());

        return Files.createDirectory(work);
    }

    private static void copyFixtures(
            Path sourceRoot, Path destination, List<String> compile, boolean skipHandler)
            throws IOException {
        try (var sources = Files.walk(sourceRoot)) {
            for (Path source :
                    sources.filter(p -> p.toString().endsWith(".java")).sorted().toList()) {
                Path target = destination.resolve(sourceRoot.relativize(source));

                // Only navigation needs the thread-safe Handler for cross-thread posts.
                if (skipHandler && target.endsWith("android/os/Handler.java")) {
                    continue;
                }

                Files.createDirectories(target.getParent());
                Files.copy(source, target);
                compile.add(target.toString());
            }
        }
    }

    private static int run(Path root, Path work, String stage, List<String> command)
            throws IOException, InterruptedException {
        Path stdout = work.resolve(stage + ".stdout");
        Path stderr = work.resolve(stage + ".stderr");
        Process process =
                new ProcessBuilder(command)
                        .directory(root.toFile())
                        .redirectOutput(stdout.toFile())
                        .redirectError(stderr.toFile())
                        .start();

        try {
            if (!process.waitFor(20, TimeUnit.SECONDS)) {
                throw new IOException(stage + " timed out after 20 seconds");
            }

            int exit = process.exitValue();

            if (exit != 0) {
                throw new IOException(
                        stage + " exited with " + exit + "\n" + Files.readString(stderr));
            }

            Files.copy(stdout, System.out);
            System.out.println();

            return exit;
        } finally {
            if (process.isAlive()) {
                process.destroyForcibly().waitFor();
            }
        }
    }
}

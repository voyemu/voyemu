// Runs AssetInputs on synthetic Git trees and checks which changes move the key of a kind.
// Usage: java src/dev/ci/test/AssetInputsTest.java src/dev/ci/AssetInputs.java [work-directory]

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.stream.Stream;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class AssetInputsTest {
    private static final String KINDS =
            """
            {"schema": 1, "inputs": ["common"], "outputs": [["built"]], "kinds": {
                "first": {"pins": [["built", "first"]], "inputs": ["first", "shared/*.c"]},
                "second": {"pins": [["built", "second"]], "inputs": ["second"]}
            }}
            """;
    private static final String TOOLCHAIN =
            """
            {
                "schema": 1,
                "compiler": {"url": "https://example.invalid/cc.tar.gz", "sha256": "%s"},
                "built": {
                    "first": {"url": "https://example.invalid/first-%s/f", "sha256": "%s", "schema": 1},
                    "second": {"url": "https://example.invalid/second/s", "sha256": "%s"}
                }
            }
            """;
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/ci/test/AssetInputsTest.java"
                            + " src/dev/ci/AssetInputs.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "asset-inputs-")
                        : Files.createTempDirectory("asset-inputs-");

        try {
            run();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println("AssetInputs test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static String toolchain(String compiler, String release, String first) {
        return TOOLCHAIN.formatted(compiler, release, first, "2".repeat(64));
    }

    private static void run() throws IOException, InterruptedException {
        git("init", "-q");
        write("src/dev/ci/assets.json", KINDS);
        write("src/app/toolchain.json", toolchain("a".repeat(64), "1", "1".repeat(64)));
        write("common/tool.cmake", "common\n");
        write("first/a.java", "first\n");
        write("shared/x.c", "x\n");
        write("shared/x.h", "header\n");
        write("second/b.java", "second\n");
        write(".gitignore", "first/ignored\n");
        git("add", "-A");
        git("-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "x");
        Map<String, String> base = keys();

        check("a key per kind", base.size() == 2 && !base.get("first").equals(base.get("second")));
        check("equal trees give equal keys", keys().equals(base));

        write("first/a.java", "changed\n");
        Map<String, String> changed = keys();
        check(
                "an input changes the key of its kind only",
                !changed.get("first").equals(base.get("first"))
                        && changed.get("second").equals(base.get("second")));
        write("first/a.java", "first\n");

        write("shared/x.h", "other header\n");
        check("a file outside the pathspecs is no input", keys().equals(base));

        write("first/ignored", "ignored\n");
        check("an ignored file is no input", keys().equals(base));

        write("first/new.java", "new\n");
        check("an untracked file is an input", !keys().get("first").equals(base.get("first")));
        Files.delete(work.resolve("first/new.java"));

        write("common/tool.cmake", "changed\n");
        check(
                "a common input changes every key",
                !keys().get("first").equals(base.get("first"))
                        && !keys().get("second").equals(base.get("second")));
        write("common/tool.cmake", "common\n");

        write("src/app/toolchain.json", toolchain("a".repeat(64), "9", "9".repeat(64)));
        check("the pins of the outputs are no input", keys().equals(base));

        write("src/app/toolchain.json", toolchain("b".repeat(64), "1", "1".repeat(64)));
        check(
                "another pinned input changes every key",
                !keys().get("first").equals(base.get("first"))
                        && !keys().get("second").equals(base.get("second")));
        write("src/app/toolchain.json", toolchain("a".repeat(64), "1", "1".repeat(64)));

        check("the tree is restored", keys().equals(base));
    }

    private static Map<String, String> keys() throws IOException, InterruptedException {
        String java = ProcessHandle.current().info().command().orElse("java");
        Process process =
                new ProcessBuilder(java, "-Xmx128m", checker.toString(), work.toString())
                        .redirectErrorStream(true)
                        .start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);

        if (process.waitFor() != 0) {
            throw new IOException("AssetInputs failed: " + output);
        }

        Map<String, String> keys = new LinkedHashMap<>();

        for (String line : output.split("\n")) {
            String[] parts = line.split("\t");
            keys.put(parts[0], parts[1]);
        }

        return keys;
    }

    private static void check(String name, boolean passed) {
        cases++;

        if (!passed) {
            FAILURES.add("FAIL " + name);
        }
    }

    private static void write(String path, String text) throws IOException {
        Path file = work.resolve(path);
        Files.createDirectories(file.getParent());
        Files.writeString(file, text, StandardCharsets.UTF_8);
    }

    private static void git(String... args) throws IOException, InterruptedException {
        List<String> command = new ArrayList<>(List.of("git", "-C", work.toString()));
        command.addAll(List.of(args));
        Process process = new ProcessBuilder(command).redirectErrorStream(true).start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);

        if (process.waitFor() != 0) {
            throw new IOException("git " + String.join(" ", args) + " failed: " + output);
        }
    }

    private static void delete(Path root) throws IOException {
        try (Stream<Path> walk = Files.walk(root)) {
            for (Path path : walk.sorted(Comparator.reverseOrder()).toList()) {
                Files.delete(path);
            }
        }
    }
}

// Runs ChangeScope on synthetic changes and a synthetic build tree: which changes need the
// source-fixture suites and Error Prone, and which clang-tidy targets a change selects through the
// recorded Ninja dependencies.
// Usage: java src/dev/ci/test/ChangeScopeTest.java src/dev/ci/ChangeScope.java [work-directory]

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.stream.Stream;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class ChangeScopeTest {
    private static Path tool;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    private ChangeScopeTest() {}

    public static void main(String[] args) throws Exception {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/ci/test/ChangeScopeTest.java"
                            + " src/dev/ci/ChangeScope.java [work-directory]");
            System.exit(2);
        }
        tool = Path.of(args[0]).toAbsolutePath();
        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }
        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "change-scope-")
                        : Files.createTempDirectory("change-scope-");
        work = work.toRealPath();
        try {
            scope();
            tidy();
        } finally {
            delete(work);
        }
        if (!FAILURES.isEmpty()) {
            FAILURES.forEach(System.err::println);
            System.exit(1);
        }
        System.out.println("PASS ChangeScope " + cases + " cases");
    }

    private static void scope() throws Exception {
        expect(
                "C++ source",
                run("scope", List.of("src/app/api/api.cpp")),
                "prepare=false\njava=false\n");
        expect(
                "profile",
                run("scope", List.of("profiles/p/profile.json")),
                "prepare=true\njava=false\n");
        expect(
                "check source",
                run("scope", List.of("src/dev/checks/CheckDocs.java")),
                "prepare=false\njava=true\n");
        expect(
                "guest component",
                run("scope", List.of("src/guest/android/x/component.json")),
                "prepare=true\njava=true\n");
        expect(
                "preparation pins",
                run("scope", List.of("README.md", "src/prepare/libraries.json")),
                "prepare=true\njava=true\n");
        expect(
                "documentation",
                run("scope", List.of("docs/dev/ci.md")),
                "prepare=false\njava=false\n");
    }

    private static void tidy() throws Exception {
        Path build = work.resolve(".local/build/tree");
        Files.createDirectories(build.resolve("tidy"));
        Files.writeString(
                build.resolve("tidy/files.txt"),
                "src/app/a.cpp\nsrc/app/b.cpp\nsrc/app/c.test.cpp\n");
        // Relative and absolute dependency paths, as Ninja records them from depfiles.
        Files.writeString(
                build.resolve("deps.txt"),
                String.join(
                        "\n",
                        "CMakeFiles/x.dir/a.cpp.o: #deps 2, deps mtime 1 (VALID)",
                        "    ../../../src/app/a.cpp",
                        "    ../../../src/app/shared.hpp",
                        "",
                        "CMakeFiles/x.dir/b.cpp.o: #deps 2, deps mtime 1 (VALID)",
                        "    " + work.resolve("src/app/b.cpp"),
                        "    " + work.resolve("src/app/other.hpp"),
                        "",
                        "CMakeFiles/y.dir/c.test.cpp.o: #deps 3, deps mtime 1 (VALID)",
                        "    ../../../src/app/c.test.cpp",
                        "    ../../../src/app/shared.hpp",
                        "    ../../../src/app/a.cpp",
                        "",
                        "CMakeFiles/z.dir/third_party/t.c.o: #deps 2, deps mtime 1 (VALID)",
                        "    ../../../src/app/third_party/t.c",
                        "    ../../../src/app/shared.hpp",
                        ""));
        expect(
                "shared header",
                tidyRun(List.of("src/app/shared.hpp")),
                "tidy/src/app/a.cpp.check\ntidy/src/app/c.test.cpp.check\n");
        expect(
                "source and document",
                tidyRun(List.of("docs/x.md", "src/app/b.cpp")),
                "tidy/src/app/b.cpp.check\n");
        expect(
                "included source",
                tidyRun(List.of("src/app/a.cpp")),
                "tidy/src/app/a.cpp.check\ntidy/src/app/c.test.cpp.check\n");
        expect("unchecked source", tidyRun(List.of("src/app/third_party/t.c")), "");
        expect(
                "clang-tidy configuration",
                tidyRun(List.of("config/config-clang-tidy.yaml")),
                "tidy-check\n");
        expect("build logic", tidyRun(List.of("src/app/tidy.cmake")), "tidy-check\n");
        expect("documentation only", tidyRun(List.of("README.md")), "");
    }

    private static String tidyRun(List<String> changes) throws Exception {
        return run("tidy", changes, ".local/build/tree", ".local/build/tree/deps.txt");
    }

    private static String run(String mode, List<String> changes, String... rest) throws Exception {
        Path list = work.resolve("changes.txt");
        Files.writeString(list, String.join("\n", changes) + "\n");
        List<String> command = new ArrayList<>();
        command.add(Path.of(System.getProperty("java.home"), "bin", "java").toString());
        command.add(tool.toString());
        command.add(mode);
        command.add(list.toString());
        command.addAll(List.of(rest));
        Process process =
                new ProcessBuilder(command)
                        .directory(work.toFile())
                        .redirectErrorStream(true)
                        .start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        if (process.waitFor() != 0) {
            return "exit " + process.exitValue() + ": " + output;
        }
        return output.replace("\r\n", "\n");
    }

    private static void expect(String name, String actual, String expected) {
        cases++;
        if (!actual.equals(expected)) {
            FAILURES.add("FAIL " + name + ": expected [" + expected + "] got [" + actual + "]");
        }
    }

    private static void delete(Path path) throws IOException {
        try (Stream<Path> files = Files.walk(path)) {
            for (Path file : files.sorted(Comparator.reverseOrder()).toList()) {
                Files.delete(file);
            }
        }
    }
}

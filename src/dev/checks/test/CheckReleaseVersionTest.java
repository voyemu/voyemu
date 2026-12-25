// Runs CheckReleaseVersion on synthetic project trees and checks its exit code and findings for the
// version and release date of src/app/CMakeLists.txt against the changelog headings.
// Usage: java src/dev/checks/test/CheckReleaseVersionTest.java
// src/dev/checks/CheckReleaseVersion.java
//        [work-directory]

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
public final class CheckReleaseVersionTest {
    private static final String CMAKE = "src/app/CMakeLists.txt";
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/checks/test/CheckReleaseVersionTest.java"
                            + " src/dev/checks/CheckReleaseVersion.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "check-release-version-")
                        : Files.createTempDirectory("check-release-version-");

        try {
            run();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println(
                "CheckReleaseVersion test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static Map<String, String> tree(String version, String date, String heading) {
        Map<String, String> files = new LinkedHashMap<>();

        files.put(
                CMAKE,
                "project(voyemu_native)\nset(VOYEMU_VERSION \""
                        + version
                        + "\")\nset(VOYEMU_RELEASE_DATE \""
                        + date
                        + "\")\n");
        files.put("CHANGELOG.md", "# Changelog\n\n" + heading + "\n\n- Item.\n\n## 0.9.0\n");
        files.put(
                "CHANGELOG.ru.md",
                "# История изменений\n\n" + heading + "\n\n- Пункт.\n\n## 0.9.0\n");

        return files;
    }

    private static void run() throws IOException, InterruptedException {
        expect(
                "dated release",
                tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07"),
                0,
                "Release version check: 1.0.0-beta8 of 2026-12-07, 0 problems");
        expect(
                "release in preparation keeps no cmake date",
                tree("1.0.0-beta8", "", "## 1.0.0-beta8"),
                0,
                "Release version check: 1.0.0-beta8 in preparation, 0 problems");
        expect("stable release", tree("1.0.0", "2027-01-01", "## 1.0.0 — 2027-01-01"), 0, "");

        expect(
                "version behind the changelog",
                tree("1.0.0-beta7", "2026-12-06", "## 1.0.0-beta8 — 2026-12-06"),
                1,
                "CHANGELOG.md: first heading names 1.0.0-beta8, "
                        + CMAKE
                        + " sets VOYEMU_VERSION 1.0.0-beta7");
        expect(
                "both changelogs",
                tree("1.0.0-beta7", "2026-12-06", "## 1.0.0-beta8 — 2026-12-06"),
                1,
                "2 problems");
        expect(
                "stale release date",
                tree("1.0.0-beta7", "2026-12-03", "## 1.0.0-beta7 — 2026-12-06"),
                1,
                "CHANGELOG.ru.md: first heading dates 2026-12-06, "
                        + CMAKE
                        + " sets VOYEMU_RELEASE_DATE 2026-12-03");
        expect(
                "preparation that still dates itself",
                tree("1.0.0-beta8", "2026-12-06", "## 1.0.0-beta8"),
                1,
                "CHANGELOG.md: the first heading names a release in preparation, but "
                        + CMAKE
                        + " still sets VOYEMU_RELEASE_DATE 2026-12-06");
        expect(
                "undated cmake release date",
                tree("1.0.0-beta8", "", "## 1.0.0-beta8 — 2026-12-07"),
                1,
                "CHANGELOG.md: first heading dates 2026-12-07, "
                        + CMAKE
                        + " sets VOYEMU_RELEASE_DATE no date");
        expect(
                "unversioned heading",
                tree("1.0.0-beta8", "2026-12-06", "## Unreleased"),
                1,
                "CHANGELOG.md: first heading \"## Unreleased\" is not");
        expect(
                "hyphen instead of dash",
                tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 - 2026-12-07"),
                1,
                "is not \"## VERSION\"");

        Map<String, String> files =
                tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07");
        files.put("CHANGELOG.ru.md", "# История изменений\n\n## 1.0.0-beta8\n");
        expect(
                "headings differ",
                files,
                1,
                "CHANGELOG.ru.md: first heading \"## 1.0.0-beta8\" differs from"
                        + " \"## 1.0.0-beta8 — 2026-12-07\" of CHANGELOG.md");

        files = tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07");
        files.put(CMAKE, "set(VOYEMU_RELEASE_DATE \"2026-12-07\")\n");
        expect("no version", files, 1, CMAKE + ": no set(VOYEMU_VERSION \"...\")");

        files = tree("1.0.0 beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07");
        expect("malformed version", files, 1, "VOYEMU_VERSION \"1.0.0 beta8\" is malformed");

        files = tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07");
        files.put("CHANGELOG.md", "# Changelog\n");
        expect("no heading", files, 1, "CHANGELOG.md: no \"## \" heading");

        files = tree("1.0.0-beta8", "2026-12-07", "## 1.0.0-beta8 — 2026-12-07");
        files.remove("CHANGELOG.ru.md");
        expect("missing changelog", files, 1, "CHANGELOG.ru.md: missing");
    }

    private static void expect(String name, Map<String, String> files, int exit, String output)
            throws IOException, InterruptedException {
        cases++;
        Path root = work.resolve("case-" + cases);

        for (Map.Entry<String, String> file : files.entrySet()) {
            Path path = root.resolve(file.getKey());
            Files.createDirectories(path.getParent());
            Files.writeString(path, file.getValue(), StandardCharsets.UTF_8);
        }

        String java = ProcessHandle.current().info().command().orElse("java");
        Process process =
                new ProcessBuilder(
                                java,
                                "-Xmx128m",
                                "-Dstdout.encoding=UTF-8",
                                checker.toString(),
                                root.toString())
                        .redirectErrorStream(true)
                        .start();
        String result = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        int code = process.waitFor();

        if (code != exit || !result.contains(output)) {
            FAILURES.add(
                    "FAIL "
                            + name
                            + ": expected exit "
                            + exit
                            + " with \""
                            + output
                            + "\", got exit "
                            + code
                            + ":\n"
                            + result);
        }
    }

    private static void delete(Path path) throws IOException {
        try (Stream<Path> walk = Files.walk(path)) {
            for (Path entry : walk.sorted(Comparator.reverseOrder()).toList()) {
                Files.delete(entry);
            }
        }
    }
}

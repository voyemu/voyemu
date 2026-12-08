// Runs CheckProfileDuplicates on synthetic git trees and checks its exit code and findings.
// Usage: java src/dev/checks/test/CheckProfileDuplicatesTest.java
// src/dev/checks/CheckProfileDuplicates.java [work-directory]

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
public final class CheckProfileDuplicatesTest {
    private static final String FIRST = "profiles/free-11-sample-20990101-1.2.3";
    private static final String SECOND = "profiles/free-09-sample-20990101-4.5.6";
    private static final String LIST = "config/config-profile-duplicates.txt";
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/checks/test/CheckProfileDuplicatesTest.java"
                            + " src/dev/checks/CheckProfileDuplicates.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "check-profile-duplicates-")
                        : Files.createTempDirectory("check-profile-duplicates-");

        try {
            run();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println(
                "CheckProfileDuplicates test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static Map<String, String> valid() {
        Map<String, String> files = new LinkedHashMap<>();

        files.put(FIRST + "/profile.json", "{\"platform\": \"qinggan11\"}\n");
        files.put(SECOND + "/profile.json", "{\"platform\": \"qinggan09\"}\n");
        files.put("profiles/common/components/canbus/src/Shared.java", "class Shared {}\n");
        files.put(FIRST + "/components/canbus/component.json", "{\"type\": \"apk\"}\n");
        files.put(SECOND + "/components/canbus/component.json", "{\"type\": \"jar\"}\n");

        return files;
    }

    private static void run() throws IOException, InterruptedException {
        expect("valid tree", valid(), List.of(), 0, "0 copies, 0 outside the list");

        Map<String, String> files = valid();
        files.put(FIRST + "/components/canbus/src/Copy.java", "class Copy {}\n");
        files.put(SECOND + "/components/canbus/src/Copy.java", "class Copy {}\n");
        expect(
                "copy in two profiles",
                files,
                List.of(),
                1,
                FIRST
                        + "/components/canbus/src/Copy.java: same bytes as "
                        + SECOND
                        + "/components/canbus/src/Copy.java");
        expect(
                "both copies are reported",
                files,
                List.of(),
                1,
                SECOND + "/components/canbus/src/Copy.java: same bytes as " + FIRST);

        files = valid();
        files.put(FIRST + "/components/canbus/src/Shared.java", "class Shared {}\n");
        expect(
                "copy of a common file under another name in a profile",
                files,
                List.of(),
                1,
                FIRST
                        + "/components/canbus/src/Shared.java: same bytes as"
                        + " profiles/common/components/canbus/src/Shared.java");

        files = valid();
        files.put(
                "profiles/common-qinggan-11/components/canbus/src/Shared.java",
                "class Shared {}\n");
        expect("copies among common directories", files, List.of(), 0, "0 copies");

        files = valid();
        files.put(
                "profiles/common-qinggan-11/components/canbus/src/Platform.java",
                "class Platform {}\n");
        files.put(FIRST + "/components/canbus/src/Platform.java", "class Platform {}\n");
        expect(
                "copy of a platform common file in a profile of its platform",
                files,
                List.of(),
                1,
                FIRST
                        + "/components/canbus/src/Platform.java: same bytes as"
                        + " profiles/common-qinggan-11/components/canbus/src/Platform.java");

        files = valid();
        files.put(
                "profiles/common-qinggan-11/components/canbus/src/Platform.java",
                "class Platform {}\n");
        files.put(SECOND + "/components/canbus/src/Platform.java", "class Platform {}\n");
        expect(
                "platform common file stays out of another platform",
                files,
                List.of(),
                0,
                "0 copies");

        files = valid();
        files.put(FIRST + "/files/a.xml", "<same/>\n");
        files.put(FIRST + "/files/b.xml", "<same/>\n");
        files.put(FIRST + "/files/empty.txt", "");
        files.put(SECOND + "/files/empty.txt", "");
        expect("copies inside one profile and empty files", files, List.of(), 0, "0 copies");

        files = valid();
        files.put(FIRST + "/components/canbus/src/Copy.java", "class Copy {}\n");
        files.put(SECOND + "/files/Copy.java", "class Copy {}\n");
        files.put(
                LIST,
                "# comment\n"
                        + FIRST
                        + "/components/canbus/ after the sharing branch\n"
                        + SECOND
                        + "/files/Copy.java after the sharing branch\n");
        expect("listed directory and file", files, List.of(), 0, "2 copies, 0 outside the list");

        files.put(LIST, FIRST + "/components/canbus/ after the sharing branch\n");
        expect(
                "unlisted copy of a listed one",
                files,
                List.of(),
                1,
                SECOND + "/files/Copy.java: same bytes as " + FIRST);

        files = valid();
        files.put(LIST, FIRST + "/components/canbus/ after the sharing branch\n");
        expect(
                "stale entry",
                files,
                List.of(),
                1,
                FIRST + "/components/canbus/: listed in " + LIST + " without a copy");

        files = valid();
        files.put(FIRST + "/components/canbus/src/Copy.java", "class Copy {}\n");
        files.put(SECOND + "/components/canbus/src/Copy.java", "class Copy {}\n");
        files.put(LIST, FIRST + "/components/canbus/\n" + SECOND + "/components/canbus/ reason\n");
        expect(
                "entry without a reason",
                files,
                List.of(),
                1,
                LIST + ": entry without a reason: " + FIRST + "/components/canbus/");

        files = valid();
        files.put(FIRST + "/components/canbus/src/Copy.java", "class Copy {}\n");
        files.put(SECOND + "/components/local/src/Copy.java", "class Copy {}\n");
        expect(
                "untracked files are not checked",
                files,
                List.of(SECOND + "/components/local/src/Copy.java"),
                0,
                "0 copies");
    }

    private static void expect(
            String name, Map<String, String> files, List<String> untracked, int exit, String output)
            throws IOException, InterruptedException {
        cases++;
        Path root = work.resolve("case-" + cases);

        for (Map.Entry<String, String> file : files.entrySet()) {
            Path path = root.resolve(file.getKey());
            Files.createDirectories(path.getParent());
            Files.writeString(path, file.getValue(), StandardCharsets.UTF_8);
        }

        git(root, "init", "-q");

        for (String file : files.keySet()) {
            if (!untracked.contains(file)) {
                git(root, "add", "--", file);
            }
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

    private static void git(Path root, String... arguments)
            throws IOException, InterruptedException {
        List<String> command = new ArrayList<>(List.of("git", "-C", root.toString()));

        command.addAll(List.of(arguments));
        Process process = new ProcessBuilder(command).redirectErrorStream(true).start();
        String result = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);

        if (process.waitFor() != 0) {
            throw new IOException("git " + String.join(" ", arguments) + " failed: " + result);
        }
    }

    private static void delete(Path path) throws IOException {
        try (Stream<Path> walk = Files.walk(path)) {
            for (Path entry : walk.sorted(Comparator.reverseOrder()).toList()) {
                entry.toFile().setWritable(true);
                Files.delete(entry);
            }
        }
    }
}

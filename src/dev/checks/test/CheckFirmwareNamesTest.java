// Runs CheckFirmwareNames on synthetic git trees and checks its exit code and findings.
// Usage: java src/dev/checks/test/CheckFirmwareNamesTest.java
// src/dev/checks/CheckFirmwareNames.java [work-directory]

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
public final class CheckFirmwareNamesTest {
    private static final String FIRST = "profiles/free-09-sample-20990101-6.0.3";
    private static final String SECOND = "profiles/free-11-sample-20990101-6.11.1";
    private static final String THIRD = "profiles/free-09-sample-20990101-nxp-rc45";
    private static final String LIST = "config/config-firmware-names.txt";
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/checks/test/CheckFirmwareNamesTest.java"
                            + " src/dev/checks/CheckFirmwareNames.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "check-firmware-names-")
                        : Files.createTempDirectory("check-firmware-names-");

        try {
            run();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println(
                "CheckFirmwareNames test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static Map<String, String> valid() {
        Map<String, String> files = new LinkedHashMap<>();

        files.put(FIRST + "/profile.json", "{\"platform\": \"qinggan09\"}\n");
        files.put(SECOND + "/profile.json", "{\"platform\": \"qinggan11\"}\n");
        files.put(THIRD + "/profile.json", "{\"board\": \"nxp\"}\n");
        files.put("profiles/common-qinggan-09/components/kernel/can.c", "int can;\n");
        files.put(
                "src/app/profiles/select.cpp",
                "bool qinggan11 = platform == \"qinggan11\" && board == \"nxp\";\n");
        files.put(".github/workflows/ci.yml", "name: CI\n");

        return files;
    }

    private static void run() throws IOException, InterruptedException {
        expect(
                "valid tree",
                valid(),
                0,
                "tokens [603, 611, 6111, a11, a9, rc45], 0 listed hits, 0 hits outside the list");

        expectHit("snake case identifier", "void repair_a9_labels();", "a9 in a9");
        expectHit("upper-case comment word", "// The A11 front module", "a11 in A11");
        expectHit(
                "camel case after a lower-case letter",
                "class Free603Guard {};",
                "603 in Free603Guard");
        expectHit("camel case word", "bool guardA9Usb();", "a9 in guardA9Usb");
        expectHit("number after letters", "int exact611 = 1;", "611 in exact611");
        expectHit("number in a kebab step id", "auto step = \"policy-6111\";", "6111 in 6111");
        expectHit("rc tag", "auto id = \"capture-rc45\";", "rc45 in rc45");
        expectHit("number joined by an underscore", "int theme_611 = 1;", "611 in 611");
        expectClean("CAN id hex literal", "int id = 0x3A9 + 0x611;");
        expectClean("hash", "auto pin = \"a9b603c611d0a9e1f2a3b4c5d6e7f8a9b0c1d2e3\";");
        expectClean("numeric value", "{603, \"cfg_auto_parking\", 1, 1},");
        expectClean("accessibility word", "bool a11y = true;");
        expectClean("longer number", "int v16030 = x6031 + y1603;");
        expectClean("lower-case letters after a token", "int a9x = 0; int rc451 = 0;");
        expectClean("api level and board", "int api30 = 30; auto nxp = \"nxp\"; int sa8155;");
        expectClean("lower-case token inside a word", "int data9 = 0; int src45 = 0;");

        Map<String, String> files = valid();
        files.put("src/app/prepare/a9_labels.c", "int labels;\n");
        expect(
                "source file name",
                files,
                1,
                "src/app/prepare/a9_labels.c: firmware token a9 in a9 in the file name");

        files = valid();
        files.put(FIRST + "/patches/disable-rild-a9.json", "{}\n");
        files.put(SECOND + "/components/phone-peer-611/src/Peer.java", "class Peer {}\n");
        expect(
                "step file name",
                files,
                1,
                FIRST + "/patches/disable-rild-a9.json: firmware token a9 in a9 in the file name");
        expect(
                "component directory name",
                files,
                1,
                SECOND
                        + "/components/phone-peer-611/src/Peer.java: firmware token 611 in 611 in"
                        + " the file name");

        files = valid();
        files.put("src/app/profiles/select.test.cpp", "auto a9_case = 1;\n");
        files.put("src/prepare/test/java/com/example/A9Fixture.java", "class A9Fixture {}\n");
        files.put("src/app/third_party/lib/a9.c", "int a9;\n");
        files.put("src/app/toolchain.json", "{\"a9\": 1}\n");
        files.put("docs/a9.md", "A9\n");
        expect("test text, third-party code, data and docs", files, 1, "1 hits outside the list");
        expect(
                "test file name",
                files,
                1,
                "src/prepare/test/java/com/example/A9Fixture.java: firmware token a9 in A9Fixture"
                        + " in the file name");

        files = valid();
        files.put(".github/workflows/helpers.yml", "name: a9-helpers\n");
        expect(
                "workflow text",
                files,
                1,
                ".github/workflows/helpers.yml:1: firmware token a9 in a9");

        files = valid();
        files.put("src/app/prepare/labels.cpp", "// A9 labels\n");
        files.put("src/guest/qnx/front.c", "/* A11 front */\n");
        files.put(
                LIST,
                """
                # comment
                src/app/prepare/labels.cpp after the label branch
                src/guest/ after the guest branch
                """);
        expect("listed file and directory", files, 0, "2 listed hits, 0 hits outside the list");

        files.put(LIST, "src/app/prepare/labels.cpp after the label branch\n");
        expect("unlisted file", files, 1, "src/guest/qnx/front.c:1: firmware token a11 in A11");

        files = valid();
        files.put(LIST, "src/app/prepare/labels.cpp after the label branch\n");
        expect(
                "stale entry",
                files,
                1,
                "src/app/prepare/labels.cpp: listed in " + LIST + " without firmware names");

        files = valid();
        files.put("src/app/prepare/labels.cpp", "// A9 labels\n");
        files.put(LIST, "src/app/prepare/labels.cpp\n");
        expect(
                "entry without a reason",
                files,
                1,
                LIST + ": entry without a reason: src/app/prepare/labels.cpp");
    }

    private static void expectHit(String name, String line, String token)
            throws IOException, InterruptedException {
        Map<String, String> files = valid();

        files.put("src/app/profiles/code.cpp", "// header\n" + line + "\n");
        expect(name, files, 1, "src/app/profiles/code.cpp:2: firmware token " + token);
    }

    private static void expectClean(String name, String line)
            throws IOException, InterruptedException {
        Map<String, String> files = valid();

        files.put("src/app/profiles/code.cpp", line + "\n");
        expect(name, files, 0, "0 hits outside the list");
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

        git(root, "init", "-q");
        git(root, "add", "-A");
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

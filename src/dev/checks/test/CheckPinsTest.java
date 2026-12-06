// Runs CheckPins on synthetic project trees and checks its exit code and findings.
// Usage: java src/dev/checks/test/CheckPinsTest.java src/dev/checks/CheckPins.java [work-directory]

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
public final class CheckPinsTest {
    private static final String SHA =
            "2cec05f39c20ee621f14926195664e66e6017190ac8e4bbdb16d86082e43c5da";
    private static final String OTHER = "1".repeat(64);
    private static final String LICENSE = "3".repeat(64);
    private static final String ORIGIN = "https://example.invalid/releases/tool-1.0.tar.gz";
    private static final String NAME = SHA + "-tool-1.0.tar.gz";
    private static final String SDK = "https://dl.example.invalid/sdk/";
    private static final String RELEASES =
            "https://github.com/voyemu/voyemu-deps/releases/download/";
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/checks/test/CheckPinsTest.java"
                            + " src/dev/checks/CheckPins.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "check-pins-")
                        : Files.createTempDirectory("check-pins-");

        try {
            run();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println("CheckPins test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static String manifest(String name, String url, String sha, String license) {
        return "{\n"
                + "  \"schema\": 1,\n"
                + "  \"licenses\": {\"MIT\": {\"url\": \"https://example.invalid/MIT.txt\","
                + " \"sha256\": \""
                + LICENSE
                + "\"}},\n  \"files\": [\n    {\"name\": \""
                + name
                + "\", \"url\": \""
                + url
                + "\", \"sha256\": \""
                + sha
                + "\", \"license\": \""
                + license
                + "\"}\n  ]\n}\n";
    }

    private static String pin(String url, String sha) {
        return "{\"tool\": {\"url\": \"" + url + "\", \"sha256\": \"" + sha + "\"}}\n";
    }

    private static Map<String, String> valid(String manifest) {
        Map<String, String> files = new LinkedHashMap<>();

        files.put("src/app/mirror.json", manifest);
        files.put("config/config-upstream-pins.txt", "# comment\n" + SDK + " license: no copies\n");
        files.put("src/app/toolchain.json", pin(RELEASES + "mirror-2/" + NAME, SHA));
        files.put("profiles/sample/profile.json", pin(SDK + "image.zip", OTHER));
        files.put(
                "src/app/assets.json", pin(RELEASES + "e2fs-helpers-0123abcd/a9-linux-x64", OTHER));

        return files;
    }

    private static void run() throws IOException, InterruptedException {
        String manifest = manifest(NAME, ORIGIN, SHA, "MIT");

        expect("valid tree", valid(manifest), 0, "0 problems");

        Map<String, String> files = valid(manifest);
        files.put("src/app/toolchain.json", pin(ORIGIN, SHA));
        expect(
                "upstream pin of a mirrored file",
                files,
                1,
                ORIGIN + " is neither mirrored in voyemu-deps nor upstream-only");

        files = valid(manifest);
        files.put("src/app/toolchain.json", pin(RELEASES + "mirror-00000000/" + NAME, SHA));
        expect(
                "release of a manifest version",
                files,
                1,
                "mirror pin names mirror-00000000 instead of mirror-2");

        files = valid(manifest);
        files.put("src/app/toolchain.json", pin(RELEASES + "mirror-2/" + OTHER + "-tool", OTHER));
        expect("asset missing from the manifest", files, 1, "has no file " + OTHER + "-tool");

        files = valid(manifest);
        files.put("src/app/toolchain.json", pin(RELEASES + "mirror-2/" + NAME, OTHER));
        expect("SHA-256 differs from the manifest", files, 1, "SHA-256 differs from");

        files = valid(manifest);
        files.put("src/app/toolchain.json", "{}\n");
        expect("unpinned mirror entry", files, 1, "no pin names the mirrored file " + NAME);

        files = valid(manifest);
        files.put("profiles/sample/profile.json", "{}\n");
        expect("unused upstream prefix", files, 1, "no pin starts with the upstream prefix " + SDK);

        String renamed = manifest(OTHER + "-tool.tar.gz", ORIGIN, SHA, "MIT");
        files = valid(renamed);
        files.put(
                "src/app/toolchain.json",
                pin(RELEASES + "mirror-1/" + OTHER + "-tool.tar.gz", SHA));
        expect("asset name not derived from the pin", files, 1, "name must be " + NAME);

        String unlicensed = manifest(NAME, ORIGIN, SHA, "Apache-2.0 WITH LLVM-exception");
        files = valid(unlicensed);
        files.put("src/app/toolchain.json", pin(RELEASES + "mirror-2/" + NAME, SHA));
        expect("license without text", files, 1, "license Apache-2.0 has no text in licenses");

        files = valid(manifest);
        files.put("src/prepare/test/fixtures/pins.json", pin("https://fixture.invalid/x", OTHER));
        expect("test fixtures are not pins", files, 0, "0 problems");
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

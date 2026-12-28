// Runs AssetPins on synthetic Git trees: which changes move the key of a kind, and how check, write
// release and local treat the pins and the built files.
// Usage: java src/dev/ci/test/AssetPinsTest.java src/dev/ci/AssetPins.java [work-directory]

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HexFormat;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.stream.Stream;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class AssetPinsTest {
    private static final String RELEASES =
            "https://github.com/voyemu/voyemu-deps/releases/download/";
    private static final String KINDS =
            """
            {"schema": 1, "inputs": ["common"], "outputs": [["built"]], "kinds": {
                "first": {"pins": [["built", "first"]], "extra": ["NOTICE"],
                    "inputs": ["first", "shared/*.c"]},
                "second": {"pins": [["built", "second"]], "inputs": ["second"]},
                "x86_64": {"pins": [["built", "x86_64"]], "inputs": ["second"]},
                "described": {"pins": [["built", "second"]], "extra": ["pin.json"],
                    "descriptor": "pin.json", "inputs": ["second"]}
            }}
            """;
    private static Path checker;
    private static Path work;
    private static int cases;
    private static final List<String> FAILURES = new ArrayList<>();

    public static void main(String[] args) throws Exception {
        if (args.length < 1 || args.length > 2) {
            System.err.println(
                    "Usage: java src/dev/ci/test/AssetPinsTest.java"
                            + " src/dev/ci/AssetPins.java [work-directory]");
            System.exit(2);
        }

        checker = Path.of(args[0]).toAbsolutePath();

        if (args.length == 2) {
            Files.createDirectories(Path.of(args[1]));
        }

        work =
                args.length == 2
                        ? Files.createTempDirectory(Path.of(args[1]), "asset-pins-")
                        : Files.createTempDirectory("asset-pins-");

        try {
            keys();
            pins();
        } finally {
            delete(work);
        }

        FAILURES.forEach(System.out::println);
        System.out.println("AssetPins test: " + cases + " cases, " + FAILURES.size() + " failed");
        System.exit(FAILURES.isEmpty() ? 0 : 1);
    }

    private static String toolchain(String compiler, String first, String second) {
        return "{\n"
                + "    \"schema\": 1,\n"
                + "    \"compiler\": {\n"
                + "        \"url\": \"https://example.invalid/cc.tar.gz\",\n"
                + "        \"sha256\": \""
                + compiler
                + "\",\n"
                + "        \"flags\": [\n"
                + "            \"-O2\",\n"
                + "            \"say \\\"hi\\\"\"\n"
                + "        ],\n"
                + "        \"empty\": {},\n"
                + "        \"none\": []\n"
                + "    },\n"
                + "    \"built\": {\n"
                + "        \"first\": {\n"
                + "            \"linux\": {\n"
                + "                \"url\": \""
                + RELEASES
                + "first-00000000/f-linux\",\n"
                + "                \"sha256\": \""
                + first
                + "\"\n"
                + "            },\n"
                + "            \"schema\": 1.0\n"
                + "        },\n"
                + "        \"second\": {\n"
                + "            \"url\": \""
                + RELEASES
                + "second-00000000/s.zip\",\n"
                + "            \"sha256\": \""
                + second
                + "\",\n"
                + "            \"flag\": true\n"
                + "        },\n"
                + "        \"x86_64\": {\n"
                + "            \"url\": \""
                + RELEASES
                + "x86_64-00000000/u-linux\",\n"
                + "            \"sha256\": \""
                + "1".repeat(64)
                + "\"\n"
                + "        }\n"
                + "    }\n"
                + "}\n";
    }

    private static void keys() throws Exception {
        git("init", "-q");
        write("src/dev/ci/assets.json", KINDS);
        write("src/app/toolchain.json", toolchain("a".repeat(64), "1".repeat(64), "2".repeat(64)));
        write("common/tool.cmake", "common\n");
        write("first/a.java", "first\n");
        write("shared/x.c", "x\n");
        write("shared/x.h", "header\n");
        write("second/b.java", "second\n");
        write(".gitignore", "first/ignored\n.local/\n");
        git("add", "-A");
        git("-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "x");
        Map<String, String> base = keysOf();

        check("a key per kind", base.size() == 4 && !base.get("first").equals(base.get("second")));
        check("equal trees give equal keys", keysOf().equals(base));

        write("first/a.java", "changed\n");
        Map<String, String> changed = keysOf();
        check(
                "an input changes the key of its kind only",
                !changed.get("first").equals(base.get("first"))
                        && changed.get("second").equals(base.get("second")));
        write("first/a.java", "first\n");

        write("shared/x.h", "other header\n");
        check("a file outside the pathspecs is no input", keysOf().equals(base));

        write("first/ignored", "ignored\n");
        check("an ignored file is no input", keysOf().equals(base));

        write("first/new.java", "new\n");
        check("an untracked file is an input", !keysOf().get("first").equals(base.get("first")));
        Files.delete(work.resolve("first/new.java"));

        write("common/tool.cmake", "changed\n");
        Map<String, String> common = keysOf();
        check(
                "a common input changes every key",
                !common.get("first").equals(base.get("first"))
                        && !common.get("second").equals(base.get("second")));
        write("common/tool.cmake", "common\n");

        write("src/app/toolchain.json", toolchain("a".repeat(64), "9".repeat(64), "8".repeat(64)));
        check("the pins of the outputs are no input", keysOf().equals(base));

        write("src/app/toolchain.json", toolchain("b".repeat(64), "1".repeat(64), "2".repeat(64)));
        Map<String, String> pinned = keysOf();
        check(
                "another pinned input changes every key",
                !pinned.get("first").equals(base.get("first"))
                        && !pinned.get("second").equals(base.get("second")));
        write("src/app/toolchain.json", toolchain("a".repeat(64), "1".repeat(64), "2".repeat(64)));
        check("the tree is restored", keysOf().equals(base));
    }

    private static void pins() throws Exception {
        String original = toolchain("a".repeat(64), sha("old"), sha("zip"));

        write("src/app/toolchain.json", original);
        write("build/f-linux", "new");
        write("build/NOTICE", "notice");
        write("build/SHA256SUMS", "listed by the workflow\n");
        write("single/s.zip", "zip");

        check("equal bytes match their pins", run("check", "second", "single").code() == 0);
        Result differs = run("check", "first", "build");
        check(
                "changed bytes differ from their pins",
                differs.code() == 1 && differs.output().contains("f-linux"));

        check("write sets the pins", run("write", "first", "build", "first-12345678").code() == 0);
        String written = Files.readString(work.resolve("src/app/toolchain.json"));
        check(
                "the pins name the release and the built bytes",
                written.equals(
                        original.replace(RELEASES + "first-00000000/", RELEASES + "first-12345678/")
                                .replace(sha("old"), sha("new"))));
        check("the written pins match the build", run("check", "first", "build").code() == 0);
        Result release = run("release", "first");
        check(
                "release names the release of the pins",
                release.code() == 0 && release.output().equals("first-12345678\n"));

        write("src/app/toolchain.json", original);
        write("build/g-linux", "other");
        Result unpinned = run("check", "first", "build");
        check(
                "a built file without a pin is refused",
                unpinned.code() == 2
                        && unpinned.output().contains("Built file g-linux of first has no pin"));
        Files.delete(work.resolve("build/g-linux"));
        Files.delete(work.resolve("build/f-linux"));
        Result absent = run("write", "first", "build", "first-1");
        check(
                "a pin without a built file is refused",
                absent.code() == 2
                        && absent.output()
                                .contains("names f-linux, which the build did not produce")
                        && Files.readString(work.resolve("src/app/toolchain.json"))
                                .equals(original));
        write(".local/work/second/asset/s.zip", "local zip");
        String key = keysOf().get("second");
        check("local pins a local build", run("local", "second").code() == 0);
        String local = Files.readString(work.resolve("src/app/toolchain.json"));
        check(
                "a local build is pinned to the release of its key",
                local.contains(RELEASES + "second-" + key.substring(0, 8) + "/s.zip")
                        && local.contains(sha("local zip")));
        check(
                "the local list names the local file",
                Files.readString(work.resolve(".local/work/assets/SHA256SUMS"))
                        .equals(sha("local zip") + "  .local/work/second/asset/s.zip\n"));
        String repinned = Files.readString(work.resolve("src/app/toolchain.json"));
        check(
                "local keeps the pins that a local build matches",
                run("local", "second").output().contains("matches its pins")
                        && Files.readString(work.resolve("src/app/toolchain.json"))
                                .equals(repinned));
        check(
                "local without a kind removes the list",
                run("local").code() == 0
                        && !Files.exists(work.resolve(".local/work/assets/SHA256SUMS")));

        underscoreTags(original);

        write("src/app/toolchain.json", original);
        write("described/s.zip", "zip");
        write("described/pin.json", "{\"flag\": true, \"sha256\": \"" + sha("zip") + "\"}");
        check(
                "a descriptor that equals its pin matches",
                run("check", "described", "described").code() == 0);
        write("described/pin.json", "{\"sha256\": \"" + sha("zip") + "\", \"flag\": false}");
        Result descriptor = run("check", "described", "described");
        check(
                "a descriptor that differs from its pin differs",
                descriptor.code() == 1 && descriptor.output().contains("pin.json"));
        check(
                "write takes the members of the descriptor",
                run("write", "described", "described", "described-1").code() == 0
                        && Files.readString(work.resolve("src/app/toolchain.json"))
                                .contains(
                                        "\"second\": {\n"
                                                + "            \"url\": \""
                                                + RELEASES
                                                + "described-1/s.zip\",\n"
                                                + "            \"sha256\": \""
                                                + sha("zip")
                                                + "\",\n"
                                                + "            \"flag\": false\n"));
    }

    /** How write and local pin the kinds kernel-<recipe>-x86_64 and which tags they refuse. */
    private static void underscoreTags(String original) throws Exception {
        write("u/u-linux", "new kernel");
        check(
                "write pins a kind whose tag carries an underscore",
                run("write", "x86_64", "u", "x86_64-12345678").code() == 0);
        String pinned = Files.readString(work.resolve("src/app/toolchain.json"));
        check(
                "the pins of the underscore kind name its release and bytes",
                pinned.contains("\"url\": \"" + RELEASES + "x86_64-12345678/u-linux\"")
                        && pinned.contains(sha("new kernel")));
        Result foreign = run("write", "x86_64", "u", "second-12345678");
        check(
                "a tag that names another kind is refused",
                foreign.code() == 2
                        && foreign.output().contains("Invalid release tag second-12345678")
                        && Files.readString(work.resolve("src/app/toolchain.json")).equals(pinned));
        Result upper = run("write", "x86_64", "u", "x86_64-ABC");
        check(
                "an uppercase suffix of a tag is refused",
                upper.code() == 2
                        && upper.output().contains("Invalid release tag x86_64-ABC")
                        && Files.readString(work.resolve("src/app/toolchain.json")).equals(pinned));
        Result suffix = run("write", "second", "single", "second_x-1");
        check(
                "an underscore outside the name of the kind is refused",
                suffix.code() == 2
                        && suffix.output().contains("Invalid release tag second_x-1")
                        && Files.readString(work.resolve("src/app/toolchain.json")).equals(pinned));

        write("src/app/toolchain.json", original);
        write(".local/work/x86_64/asset/u-linux", "u kernel");
        String x86Key = keysOf().get("x86_64");
        Result listed = run("local", "x86_64");
        check("local pins a kind whose tag carries an underscore", listed.code() == 0);
        check(
                "a local build of the underscore kind is pinned to the release of its key and"
                        + " listed",
                listed.code() == 0
                        && Files.readString(work.resolve("src/app/toolchain.json"))
                                .contains(
                                        RELEASES + "x86_64-" + x86Key.substring(0, 8) + "/u-linux")
                        && Files.readString(work.resolve("src/app/toolchain.json"))
                                .contains(sha("u kernel"))
                        && Files.readString(work.resolve(".local/work/assets/SHA256SUMS"))
                                .equals(sha("u kernel") + "  .local/work/x86_64/asset/u-linux\n"));
        run("local");
    }

    private record Result(int code, String output) {}

    private static Result run(String... args) throws IOException, InterruptedException {
        String java = ProcessHandle.current().info().command().orElse("java");
        List<String> command =
                new ArrayList<>(List.of(java, "-Xmx128m", checker.toString(), work.toString()));

        command.addAll(List.of(args));
        Process process = new ProcessBuilder(command).redirectErrorStream(true).start();
        // The tool ends its lines with the line separator of the host, CRLF on Windows.
        String output =
                new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8)
                        .replace(System.lineSeparator(), "\n");

        return new Result(process.waitFor(), output);
    }

    private static Map<String, String> keysOf() throws IOException, InterruptedException {
        Result result = run("key");

        if (result.code() != 0) {
            throw new IOException("AssetPins failed: " + result.output());
        }

        Map<String, String> keys = new LinkedHashMap<>();

        for (String line : result.output().split("\n")) {
            String[] parts = line.split("\t");
            keys.put(parts[0], parts[1]);
        }

        return keys;
    }

    private static String sha(String text) throws NoSuchAlgorithmException {
        return HexFormat.of()
                .formatHex(
                        MessageDigest.getInstance("SHA-256")
                                .digest(text.getBytes(StandardCharsets.UTF_8)));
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
                // Git writes its objects read-only, which Windows refuses to delete.
                path.toFile().setWritable(true);
                Files.delete(path);
            }
        }
    }
}

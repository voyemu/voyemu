package com.voyemu.prepare;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.GZIPOutputStream;

public final class KernelSourceTest {
    private static void expect(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static void write(Path file, String text) throws Exception {
        Files.createDirectories(file.getParent());
        Files.writeString(file, text, StandardCharsets.ISO_8859_1);
    }

    /** One ustar member: a regular file, a directory or a symlink. */
    static final class Member {
        private final String name;
        private final int mode;
        private final String link;
        private final byte[] content;
        private final char type;

        Member(String name, int mode, String link, byte[] content, char type) {
            this.name = name;
            this.mode = mode;
            this.link = link;
            this.content = content;
            this.type = type;
        }

        Member(String name, int mode, String link, byte[] content) {
            this(name, mode, link, content, link != null ? '2' : name.endsWith("/") ? '5' : '0');
        }

        String name() {
            return name;
        }

        int mode() {
            return mode;
        }

        String link() {
            return link;
        }

        byte[] content() {
            return content;
        }

        char type() {
            return type;
        }
    }

    static Member file(String name, int mode, String text) {
        return new Member(name, mode, null, text.getBytes(StandardCharsets.UTF_8));
    }

    static Member directory(String name) {
        return new Member(name, 0755, null, new byte[0]);
    }

    static Member symlink(String name, String target) {
        return new Member(name, 0120777, target, new byte[0]);
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toAbsolutePath();

        if (args.length == 1 && System.getenv("VOYEMU_WORK_DIR") != null) {
            Path jobs = TestWorkspace.scratch(root).resolve("kernel");
            var env = KernelHostTools.environment(root, root.resolve("zig"), root.resolve("make"));
            expect(jobs.toString().equals(env.get("TMPDIR")), "host tool scratch escaped");

            for (String key : List.of("ZIG_GLOBAL_CACHE_DIR", "ZIG_LOCAL_CACHE_DIR")) {
                expect(jobs.resolve("zig-cache").toString().equals(env.get(key)), key);
            }
        }

        if (args.length == 2 && args[1].equals("without-tar")) {
            missingTool(root);

            return;
        }

        if (args.length == 4) {
            KernelSource.transport =
                    (url, target) -> {
                        expect(
                                Files.notExists(root.resolve("fetched")),
                                "Duplicate concurrent fetch");
                        expect(args[1].equals("first"), "Unexpected fetch by contender");
                        Files.createFile(root.resolve("fetched"));
                        awaitSignal(root.resolve("contending"));
                        Files.copy(root.resolve("body"), target);

                        return new KernelSource.Fetched(200, -1, Files.size(target));
                    };
            Map<String, Object> source =
                    Map.of("url", URL, "tree", args[2], "content_sha256", args[3]);
            Path output = fresh(root.resolve(args[1]));

            if (args[1].equals("first")) {
                awaitSignal(root.resolve("ready"));
                KernelSource.extract(root, source, output);
            } else {
                Files.createFile(root.resolve("ready"));
                awaitSignal(root.resolve("fetched"));
                contend(root, source, output);
            }

            return;
        }

        Path tree = root.resolve("tree");

        write(tree.resolve("src/x.txt"), "one\ntwo\nthree\nfour\n");
        write(tree.resolve("src-b.txt"), "n\n");
        write(tree.resolve("run.sh"), "#!/bin/sh\n");

        if (!System.getProperty("os.name").toLowerCase(Locale.ROOT).startsWith("windows")) {
            Files.setPosixFilePermissions(
                    tree.resolve("run.sh"), PosixFilePermissions.fromString("rwxr-xr-x"));
            // Expected values come from git write-tree and the sorted manifest of this fixture.
            String[] identity = KernelSource.identity(tree);
            expect(
                    identity[0].equals("cf1daccb1593242796dadbb9edaabf8aa262b3e6"),
                    "Git tree id differs: " + identity[0]);
            expect(
                    identity[1].equals(
                            "b7ace364d7ee2dba0b3dc6dc2e4ae7c3db6351a52249e6a311aa9cd1fe4c70c8"),
                    "Content manifest differs: " + identity[1]);
        }

        // The second hunk applies at a shifted position after the first adds a line.
        Path diff = root.resolve("change.patch");
        write(
                diff,
                """
                --- a/src/x.txt
                +++ b/src/x.txt
                @@ -1,2 +1,3 @@
                 one
                +one-and-half
                 two
                @@ -2,3 +3,3 @@
                 two
                -three
                +THREE
                 four
                """);
        KernelSource.patch(tree, diff);
        expect(
                Files.readString(tree.resolve("src/x.txt"))
                        .equals("one\none-and-half\ntwo\nTHREE\nfour\n"),
                "Patched text differs");

        // A patch whose context no longer matches, including a reapplied one, is rejected.
        String before = Files.readString(tree.resolve("src/x.txt"));
        Path stale = root.resolve("stale.patch");
        write(
                stale,
                "--- a/src/x.txt\n+++ b/src/x.txt\n@@ -2,3 +2,3 @@\n two\n-three\n+3\n four\n");
        boolean rejected = false;

        try {
            KernelSource.patch(tree, stale);
        } catch (Failure expected) {
            rejected = true;
        }

        expect(rejected, "Non-matching hunk accepted");
        expect(Files.readString(tree.resolve("src/x.txt")).equals(before), "Rejected patch wrote");

        if (!System.getProperty("os.name").toLowerCase(Locale.ROOT).startsWith("windows")) {
            Path streamed = fresh(root.resolve("streamed"));
            write(streamed.resolve("data"), "0".repeat(65537));
            Files.setPosixFilePermissions(
                    streamed.resolve("data"), PosixFilePermissions.fromString("rw-r--r--"));
            String[] pins = KernelSource.identity(streamed);
            expect(
                    pins[0].equals("3301f6177a6be06ab685ae3936cf1d46a056415e")
                            && pins[1].equals(
                                    "c2d56ea7621f394f92bbfeb32d9aed1999a0966fa6790177bd1589f8c3a4e9e2"),
                    "Multi-buffer source identity differs");
            hostArchiveLock(fresh(root.resolve("host-archive")));
            extractScenarios(root);
        }

        System.out.println("KernelSourceTest PASS");
    }

    private static void hostArchiveLock(Path project) throws Exception {
        Path job = fresh(project.resolve("job"));
        Path store = project.resolve(".local/toolchains");
        Path lock = store.resolve("download.lock");
        Path source = Files.writeString(job.resolve("input"), "host tool");
        String digest = FilesSupport.hash(source);

        Files.move(source, job.resolve(digest)); // Downloads.cached reads only the local input.
        Map<String, Object> pin = Map.of("url", URL, "sha256", digest);
        Path archive = KernelHostTools.sourceArchive(project, pin, job);
        expect(
                Files.getPosixFilePermissions(lock)
                        .equals(PosixFilePermissions.fromString("rw-------")),
                "Host tools must create a private download lock");

        for (String permissions : List.of("rw-r-----", "rw-r--r--", "rw-rw-r--")) {
            Files.setPosixFilePermissions(lock, PosixFilePermissions.fromString(permissions));
            var before = Files.readAttributes(lock, "unix:dev,ino,nlink,ctime,size,mode");
            boolean unsafe = permissions.equals("rw-rw-r--");

            for (boolean cold : List.of(false, true)) {
                if (cold) {
                    Files.move(archive, job.resolve(digest));
                }

                try {
                    KernelHostTools.sourceArchive(project, pin, job);
                    expect(!unsafe, "Writable download lock accepted");
                } catch (IOException failure) {
                    expect(
                            unsafe && failure.getMessage().contains("download lock"),
                            "Wrong lock error");
                }

                expect(
                        before.equals(
                                        Files.readAttributes(
                                                lock, "unix:dev,ino,nlink,ctime,size,mode"))
                                && Files.exists(archive) == !(cold && unsafe)
                                && Files.exists(job.resolve(digest)) == (cold && unsafe),
                        "Existing lock changed or publication escaped rejection");
            }
        }
    }

    // Archive acceptance scenarios: synthetic pins, caches and canned transport responses.

    private static final String URL =
            "https://android.googlesource.com/kernel/fixture/+archive/0123456789abcdef.tar.gz";

    private static final class Canned implements KernelSource.Transport {
        static final class Plan {
            final int status;
            final byte[] body;
            final int writeBytes;
            final long declared;

            Plan(int status, byte[] body, int writeBytes, long declared) {
                this.status = status;
                this.body = body;
                this.writeBytes = writeBytes;
                this.declared = declared;
            }
        }

        private final ArrayDeque<Plan> plans = new ArrayDeque<>();
        String unreachable;
        int repeatStatus;
        int calls;

        @Override
        public KernelSource.Fetched fetch(URI url, Path target) throws IOException {
            calls++;

            if (unreachable != null) {
                throw new IOException(unreachable);
            }

            Plan plan = plans.poll();

            if (plan == null && repeatStatus == 0) {
                throw new IllegalStateException("Unexpected transport call " + calls);
            }

            int status = plan != null ? plan.status : repeatStatus;
            byte[] body = plan != null ? plan.body : new byte[0];
            int write =
                    plan == null || plan.writeBytes < 0
                            ? body.length
                            : Math.min(plan.writeBytes, body.length);
            Files.write(target, Arrays.copyOfRange(body, 0, write));
            long declared = plan == null ? -1 : plan.declared;

            return new KernelSource.Fetched(status, declared, write);
        }
    }

    private static void extractScenarios(Path root) throws Exception {
        KernelSource.Transport original = KernelSource.transport;
        Path project = root.resolve("project");
        Path fixture = root.resolve("fixture");

        // The fixture source tree defines the pins; the archive carries the same members.
        write(fixture.resolve("Makefile"), "obj-y += can/\n");
        write(fixture.resolve("drivers/can/dev.c"), "int can_dev(void) { return 0; }\n");
        write(fixture.resolve("scripts/x.sh"), "#!/bin/sh\nexit 0\n");

        Files.setPosixFilePermissions(
                fixture.resolve("scripts/x.sh"), PosixFilePermissions.fromString("rwxr-xr-x"));

        Files.createSymbolicLink(fixture.resolve("scripts/link.sh"), Path.of("x.sh"));
        Files.createSymbolicLink(fixture.resolve("scripts/build"), Path.of("../Makefile"));
        String longName = "drivers/" + "d".repeat(100);
        write(fixture.resolve(longName), "long name");

        String[] pins = KernelSource.identity(fixture);
        byte[] archive =
                tarGz(
                        List.of(
                                file("Makefile", 0644, "obj-y += can/\n"),
                                directory("drivers/"),
                                directory("drivers/can/"),
                                file(
                                        "drivers/can/dev.c",
                                        0644,
                                        "int can_dev(void) { return 0; }\n"),
                                directory("scripts/"),
                                file("scripts/x.sh", 0755, "#!/bin/sh\nexit 0\n"),
                                symlink("scripts/link.sh", "x.sh"),
                                symlink("scripts/build", "../Makefile"),
                                new Member(
                                        "PaxHeader",
                                        0644,
                                        null,
                                        ("118 path=" + longName + "\n")
                                                .getBytes(StandardCharsets.UTF_8),
                                        'x'),
                                file("drivers/short", 0644, "long name")));
        byte[] foreign =
                tarGz(
                        List.of(
                                file("Makefile", 0644, "obj-y += can/\n"),
                                file(
                                        "drivers/can/dev.c",
                                        0644,
                                        "int can_dev(void) { return 1; }\n")));
        Map<String, Object> source = new LinkedHashMap<>();

        source.put("url", URL);
        source.put("tree", pins[0]);
        source.put("content_sha256", pins[1]);
        Path cache = project.resolve(".local/toolchains/kernel-source-" + pins[1] + ".tar.gz");

        try {
            archiveScenarios(project, cache, source, archive);
            concurrentRepair(project, cache, pins, archive);
            transportScenarios(project, cache, source, archive);
            cacheScenarios(project, cache, source, archive, foreign);
        } finally {
            KernelSource.transport = original;
        }
    }

    private static void awaitSignal(Path signal) throws Exception {
        long start = System.nanoTime();

        while (!Files.exists(signal)) {
            expect(System.nanoTime() - start < 10_000_000_000L, "Timeout waiting for " + signal);
            Thread.sleep(10);
        }
    }

    private static void contend(Path root, Map<String, Object> source, Path output)
            throws Exception {
        var repair =
                new java.util.concurrent.FutureTask<Void>(() -> {
                    KernelSource.extract(root, source, output);

                    return null;
                });
        Thread worker = Thread.ofPlatform().daemon().start(repair);
        long start = System.nanoTime();

        // Release the first JVM's transport only after the second enters FileChannel.lock().
        while (Arrays.stream(worker.getStackTrace())
                .noneMatch(frame ->
                        frame.getClassName().equals(java.nio.channels.FileChannel.class.getName())
                                && frame.getMethodName().equals("lock"))) {
            expect(!repair.isDone(), "Contender finished without waiting for the lock");
            expect(System.nanoTime() - start < 10_000_000_000L, "No concurrent lock attempt");
            Thread.sleep(10);
        }

        Files.createFile(root.resolve("contending"));
        repair.get(15, java.util.concurrent.TimeUnit.SECONDS);
    }

    private static void concurrentRepair(Path project, Path cache, String[] pins, byte[] archive)
            throws Exception {
        Files.createDirectories(cache.getParent());
        Files.write(cache, new byte[] {1, 2, 3});
        Files.write(project.resolve("body"), archive);
        var processes = new java.util.ArrayList<Process>();

        try {
            for (String name : List.of("first", "second")) {
                processes.add(
                        new ProcessBuilder(
                                        Path.of(System.getProperty("java.home"), "bin/java")
                                                .toString(),
                                        "-Xmx32m",
                                        "-XX:ActiveProcessorCount=1",
                                        "-cp",
                                        System.getProperty("java.class.path"),
                                        KernelSourceTest.class.getName(),
                                        project.toString(),
                                        name,
                                        pins[0],
                                        pins[1])
                                .inheritIO()
                                .start());
            }

            for (Process process : processes) {
                expect(
                        process.waitFor(30, java.util.concurrent.TimeUnit.SECONDS)
                                && process.exitValue() == 0,
                        "Concurrent cache repair failed");
            }
        } finally {
            for (Process process : processes) {
                if (process.isAlive()) {
                    process.destroyForcibly().waitFor(5, java.util.concurrent.TimeUnit.SECONDS);
                }
            }
        }

        for (String name : List.of("first", "second")) {
            expect(
                    Arrays.equals(pins, KernelSource.identity(project.resolve(name))),
                    "Concurrent output differs");
        }

        expect(
                list(cache.getParent()).size() == 2
                        && Arrays.equals(archive, Files.readAllBytes(cache)),
                "Concurrent repair did not preserve exactly one rejected entry");
    }

    private static void missingTool(Path project) throws Exception {
        Path cached =
                project.resolve(".local/toolchains/kernel-source-" + "0".repeat(64) + ".tar.gz");
        var source = Map.<String, Object>of("content_sha256", "0".repeat(64), "url", URL);
        List<Member> leaf = List.of(file("item", 0644, "text"));

        // With no tar in PATH, these must still fail at preflight, not KERNEL_HOST_TOOLS.
        reject(project, cached, source, tarGz(leaf, "ustar!00", "src"), "Unsupported tar header");
        reject(
                project,
                cached,
                source,
                tarGz(List.of(file("../escape", 0644, "x"))),
                "Unsafe archive member");
        reject(
                project,
                cached,
                source,
                tarGz(leaf, "ustar\0" + "00", "", 64L * 1024 * 1024 + 1),
                "file size limit");
        reject(
                project,
                cached,
                source,
                tarGz(leaf, "ustar\0" + "00", "", (1L << 33) - 1),
                "expanded tar limit");
        reject(
                project,
                cached,
                source,
                tarGz(List.of(file("a/".repeat(32) + "b", 0644, ""))),
                "path limit");
        Files.createDirectories(cached.getParent());
        byte[] valid = tarGz(List.of(file("Makefile", 0644, "test")));

        Files.write(cached, valid);
        Canned canned = new Canned();
        KernelSource.transport = canned;

        try {
            KernelSource.extract(project, source, fresh(project.resolve("dest")));
            throw new AssertionError("Accepted missing tar");
        } catch (Failure e) {
            expect(e.code.equals("KERNEL_HOST_TOOLS"), "Wrong tool error: " + e.code);
            expect(
                    canned.calls == 0 && Arrays.equals(valid, Files.readAllBytes(cached)),
                    "Tool failure invalidated cache");
        }
    }

    private static void limits(Path body) throws Exception {
        // Three headers, two padded payloads and two end blocks. Names: a/b, a, c, a/b.
        Member extension = new Member("LongLink", 0644, null, new byte[] {'a', '/', 'b', 0}, 'L');
        byte[] archive =
                tarGz(List.of(extension, file("short", 0644, "text"), symlink("c", "a/b")));

        Files.write(body, archive);
        var exact = new KernelArchive.Limits(3584, 4, 3, 8);
        KernelArchive.check(body, exact);
        over(body, new KernelArchive.Limits(3583, 4, 3, 8), "expanded tar");
        over(body, new KernelArchive.Limits(2047, 4, 3, 8), "expanded tar");
        over(body, new KernelArchive.Limits(3584, 3, 3, 8), "file size");
        over(body, new KernelArchive.Limits(3584, 4, 2, 8), "entry limit");
        over(body, new KernelArchive.Limits(3584, 4, 3, 7), "path limit");
        Files.write(body, tarGz(List.of(file("a/b/c", 0644, ""))));
        over(body, new KernelArchive.Limits(3584, 4, 2, 16), "entry limit");
        Files.write(body, tarGz(List.of(extension, file("short", 0644, ""), directory("a/"))));
        KernelArchive.check(body, exact);
        over(body, new KernelArchive.Limits(3584, 4, 2, 8), "entry limit");
        Files.write(body, tarGz(List.of()));
        KernelArchive.check(body, new KernelArchive.Limits(1024, 0, 0, 0));
        Files.write(body, tarGz(List.of()), java.nio.file.StandardOpenOption.APPEND);
        over(body, new KernelArchive.Limits(2047, 0, 0, 0), "expanded tar");
        KernelArchive.check(body, new KernelArchive.Limits(2048, 0, 0, 0));
    }

    private static void over(Path body, KernelArchive.Limits limits, String reason)
            throws Exception {
        try {
            KernelArchive.check(body, limits);
            throw new AssertionError("Accepted over-limit source: " + reason);
        } catch (Failure e) {
            expect(
                    e.code.equals("KERNEL_SOURCE") && e.getMessage().contains(reason),
                    e.getMessage());
        }
    }

    private static void archiveScenarios(
            Path project, Path cache, Map<String, Object> source, byte[] archive) throws Exception {
        Path tool = fresh(project.resolve("no-tools"));
        var command =
                new ProcessBuilder(
                        Path.of(System.getProperty("java.home"), "bin/java").toString(),
                        "-Xmx32m",
                        "-XX:ActiveProcessorCount=1",
                        "-cp",
                        System.getProperty("java.class.path"),
                        KernelSourceTest.class.getName(),
                        tool.toString(),
                        "without-tar");

        command.environment().put("PATH", tool.toString());
        Process child = command.inheritIO().start();

        if (!child.waitFor(30, java.util.concurrent.TimeUnit.SECONDS)) {
            child.destroyForcibly().waitFor(5, java.util.concurrent.TimeUnit.SECONDS);
            throw new AssertionError("Missing tar check timed out");
        }

        expect(child.exitValue() == 0, "Missing tar misclassified");

        Path partial = project.resolve("body");
        limits(partial);
        expect(
                KernelSource.copyBody(new ByteArrayInputStream(archive), partial, archive.length)
                        == archive.length,
                "Rejected exact size");
        var guarded =
                new ByteArrayInputStream(archive) {
                    @Override
                    public synchronized int read(byte[] bytes, int offset, int length) {
                        expect(length > 0, "Overflow stalled body read");

                        return super.read(bytes, offset, length);
                    }
                };
        expect(
                KernelSource.copyBody(guarded, partial, Long.MAX_VALUE) == archive.length,
                "Body limit overflow");
        var input = new ByteArrayInputStream(archive);

        try {
            KernelSource.copyBody(input, partial, 8);
            throw new AssertionError("Oversized body accepted");
        } catch (Failure e) {
            expect(
                    e.code.equals("KERNEL_SOURCE")
                            && Files.size(partial) <= 8
                            && input.available() == archive.length - 9,
                    "Body not bounded while reading");
        }

        headerScenarios(project, cache, source);
        reject(
                project,
                cache,
                source,
                tarGz(List.of(file("safe\0hidden", 0644, "x"))),
                "complete tar.gz");

        for (var members :
                List.of(
                        List.of(file("/absolute", 0644, "x")),
                        List.of(file("dir/../item", 0644, "x")),
                        List.of(file("dir\\item", 0644, "x")),
                        List.of(file("item", 0644, "x"), file("./item", 0644, "y")),
                        List.of(symlink("dir", "other"), file("dir/item", 0644, "x")),
                        List.of(file("dir/item", 0644, "x"), symlink("dir", "other")),
                        List.of(
                                new Member(
                                        "PaxHeader",
                                        0644,
                                        null,
                                        "16 path=../item\n".getBytes(StandardCharsets.UTF_8),
                                        'x'),
                                file("safe", 0644, "x")))) {
            reject(project, cache, source, tarGz(members), "Unsafe archive member");
        }

        reject(
                project,
                cache,
                source,
                tarGz(List.of(symlink("dir/up", ".."), symlink("out", "dir/up/../file"))),
                "Unsafe archive link");

        for (String pin : List.of("tree", "content_sha256")) {
            var changed = new LinkedHashMap<>(source);
            changed.put(pin, "0".repeat(Json.str(source, pin).length()));
            reject(project, cache, changed, archive, "tree differs from its pins");
        }

        reject(project, cache, source, new byte[] {1, 2, 3}, "complete tar.gz");
        reject(
                project,
                cache,
                source,
                Arrays.copyOf(archive, archive.length - 4),
                "complete tar.gz");
        var shortTar = new ByteArrayOutputStream();

        try (var gzip = new GZIPOutputStream(shortTar)) {
            gzip.write(new byte[512]);
        }

        reject(project, cache, source, shortTar.toByteArray(), "complete tar.gz");
        reject(
                project,
                cache,
                source,
                tarGz(List.of(new Member("alias", 0644, "Makefile", new byte[0], '1'))),
                "Unsupported archive type");
        reject(
                project,
                cache,
                source,
                tarGz(List.of(symlink("link", "../missing"))),
                "Unsafe archive link");
        reject(
                project,
                cache,
                source,
                tarGz(List.of(new Member("reserved", 0644, null, new byte[0], 'Z'))),
                "Unsupported archive type");
    }

    private static void headerScenarios(Path project, Path cache, Map<String, Object> source)
            throws Exception {
        Path fixture = fresh(project.resolve("header-fixture"));

        write(fixture.resolve("src/item"), "text");
        String[] pins = KernelSource.identity(fixture);
        var expected = new LinkedHashMap<>(source);
        expected.put("tree", pins[0]);
        expected.put("content_sha256", pins[1]);
        List<Member> leaf = List.of(file("item", 0644, "text"));
        List<Member> full = List.of(file("src/item", 0644, "text"));

        reject(project, cache, expected, tarGz(leaf, "ustar!00", "src"), "Unsupported tar header");
        reject(project, cache, expected, tarGz(leaf, "ustar 00", "src"), "Unsupported tar header");
        reject(project, cache, expected, tarGz(leaf, "ustar  \0", "src"), "Unsupported GNU header");

        for (byte[] archive :
                List.of(tarGz(leaf, "ustar\0" + "00", "src"), tarGz(full, "ustar  \0", ""))) {
            clean(cache);
            Canned canned = new Canned();
            canned.plans.add(new Canned.Plan(200, archive, -1, -1));
            KernelSource.transport = canned;
            Path output = fresh(project.resolve("header-dest"));
            KernelSource.extract(project, expected, output);
            expect(Files.readString(output.resolve("src/item")).equals("text"), "Wrong tar path");
        }
    }

    private static boolean noStaging(Path project) throws Exception {
        return list(project).stream()
                        .noneMatch(p -> p.getFileName().toString().startsWith(".source-"))
                && list(project.resolve(".local/toolchains")).stream()
                        .noneMatch(p -> p.getFileName().toString().startsWith(".kernel-source-"));
    }

    private static void reject(
            Path project, Path cache, Map<String, Object> source, byte[] body, String reason)
            throws Exception {
        clean(cache);
        Canned canned = new Canned();
        canned.plans.add(new Canned.Plan(200, body, -1, -1));
        KernelSource.transport = canned;
        Path destination = fresh(project.resolve("dest-rejected"));
        String message = fails(project, source, destination);
        expect(message.contains(reason), "Expected " + reason + ", got " + message);
        expect(canned.calls == 1, "Permanent refusal retried");
        expect(
                list(destination).isEmpty()
                        && list(cache.getParent()).isEmpty()
                        && noStaging(project),
                "Rejected archive left residue");
    }

    /** Fresh downloads: acceptance and offline reuse, permanent refusals, the retry budget. */
    private static void transportScenarios(
            Path project, Path cache, Map<String, Object> source, byte[] archive) throws Exception {

        // A fresh download is unpacked, verified and accepted; a repeat uses the cache
        // without any transport call.
        clean(cache);
        Canned canned = new Canned();
        canned.plans.add(new Canned.Plan(200, archive, -1, -1));
        KernelSource.transport = canned;
        Path destination = fresh(project.resolve("dest"));
        KernelSource.extract(project, source, destination);
        expect(
                Files.readString(destination.resolve("Makefile")).equals("obj-y += can/\n"),
                "Kernel source file differs");
        expect(
                Files.isExecutable(destination.resolve("scripts/x.sh")),
                "Executable source mode differs");
        expect(
                Files.isSymbolicLink(destination.resolve("scripts/link.sh")),
                "Symlink source entry differs");
        expect(
                Files.isRegularFile(cache) && Arrays.equals(Files.readAllBytes(cache), archive),
                "Verified archive not accepted into the cache");
        Path reuse = fresh(project.resolve("dest-reuse"));
        canned.unreachable = "offline";
        KernelSource.extract(project, source, reuse);
        expect(canned.calls == 1, "Cached kernel source downloaded a second time");

        var wrongPins = new LinkedHashMap<>(source);
        wrongPins.put("tree", "0".repeat(40));
        canned = new Canned();
        canned.plans.add(new Canned.Plan(200, archive, -1, -1));
        KernelSource.transport = canned;
        Path refused = fresh(project.resolve("dest-pin"));
        expect(
                fails(project, wrongPins, refused).contains("tree differs from its pins")
                        && list(refused).isEmpty()
                        && list(cache.getParent()).size() == 1
                        && Arrays.equals(archive, Files.readAllBytes(cache))
                        && noStaging(project),
                "Bad pin displaced an existing cache entry");

        // A fully readable archive of another tree is a permanent refusal: no accepted
        // file and no unpacked residue.
        clean(cache);
        canned = new Canned();
        canned.plans.add(new Canned.Plan(200, foreignTreeArchive(), -1, -1));
        KernelSource.transport = canned;
        Path wrong = fresh(project.resolve("dest-wrong"));
        expect(
                fails(project, source, wrong).contains("tree differs from its pins"),
                "Wrong tree accepted");
        expect(list(wrong).isEmpty(), "Failure left unpacked files");
        expect(Files.notExists(cache, LinkOption.NOFOLLOW_LINKS), "Wrong archive cached");
        expect(list(cache.getParent()).isEmpty(), "Failure left downloads beside the cache");
        expect(noStaging(project), "Failure left working trees");

        // Rate-limited and truncated 200 responses give way to the correct archive without
        // polluting the cache with the partial body.
        clean(cache);
        canned = new Canned();
        canned.plans.add(new Canned.Plan(429, new byte[0], -1, -1));
        canned.plans.add(new Canned.Plan(200, archive, archive.length / 2, archive.length));
        canned.plans.add(new Canned.Plan(200, archive, -1, -1));
        KernelSource.transport = canned;
        KernelSource.extract(project, source, fresh(project.resolve("dest-recovered")));
        expect(canned.calls == 3, "Transport retry sequence differs");
        expect(
                Arrays.equals(Files.readAllBytes(cache), archive),
                "Accepted archive differs from the pinned one");
        expect(list(cache.getParent()).size() == 1, "Transport failure left partial downloads");

        // A permanent status stops at once.
        clean(cache);
        canned = new Canned();
        canned.plans.add(new Canned.Plan(404, new byte[0], -1, -1));
        KernelSource.transport = canned;
        expect(
                fails(project, source, fresh(project.resolve("dest-404"))).contains("HTTP 404"),
                "Permanent status not reported");
        expect(canned.calls == 1, "Permanent status retried");

        // An exhausted transport budget reports the last reason.
        clean(cache);
        canned = new Canned();
        canned.repeatStatus = 429;
        KernelSource.transport = canned;
        expect(
                fails(project, source, fresh(project.resolve("dest-limit")))
                        .contains("after 7 attempts"),
                "Attempt budget not enforced");
        expect(canned.calls == 7, "Attempt budget differs");

        // A plain HTTP URL is refused before any transport call.
        clean(cache);
        Map<String, Object> http = new LinkedHashMap<>(source);
        http.put("url", "http://android.googlesource.com/kernel/fixture.tar.gz");
        canned = new Canned();
        KernelSource.transport = canned;
        expect(
                fails(project, http, fresh(project.resolve("dest-http")))
                        .contains("HTTPS source URL required"),
                "Plain HTTP URL accepted");
        expect(canned.calls == 0, "Rejected URL reached the transport");

        // An archive member outside the tree is refused before extraction.
        clean(cache);
        canned = new Canned();
        canned.plans.add(
                new Canned.Plan(
                        200,
                        tarGz(
                                List.of(
                                        file("Makefile", 0644, "obj-y += can/\n"),
                                        file("../escape.txt", 0644, "outside\n"),
                                        file(
                                                "drivers/can/dev.c",
                                                0644,
                                                "int can_dev(void) { return 0; }\n"),
                                        symlink("scripts/link.sh", "x.sh"))),
                        -1,
                        -1));
        KernelSource.transport = canned;
        Path escape = fresh(project.resolve("dest-escape"));
        expect(
                fails(project, source, escape).contains("Unsafe archive member"),
                "Escaping archive member accepted");
        expect(noStaging(project), "Escaping member left the extract working tree");
    }

    /** Cached candidates: a damaged entry is isolated, replaced online, reported offline. */
    private static void cacheScenarios(
            Path project, Path cache, Map<String, Object> source, byte[] archive, byte[] foreign)
            throws Exception {

        // A damaged cache entry is isolated and replaced by one fresh download.
        clean(cache);
        Files.createDirectories(cache.getParent());
        Files.write(cache, new byte[] {1, 2, 3});
        Canned canned = new Canned();
        canned.plans.add(new Canned.Plan(200, archive, -1, -1));
        KernelSource.transport = canned;
        Path replaced = fresh(project.resolve("dest-replaced"));
        KernelSource.extract(project, source, replaced);
        List<Path> downloads = list(cache.getParent());
        expect(downloads.size() == 2, "Damaged cache entry not kept aside");
        Path quarantine = downloads.get(0).equals(cache) ? downloads.get(1) : downloads.get(0);
        expect(
                quarantine.getFileName().toString().endsWith(".rejected"),
                "Quarantine entry not named: " + quarantine);
        expect(
                Arrays.equals(Files.readAllBytes(quarantine), new byte[] {1, 2, 3}),
                "Damaged cache entry not preserved");

        // A failed refresh must not displace an existing entry (the pins may be wrong).
        clean(cache);
        Files.createDirectories(cache.getParent());
        Files.write(cache, foreign);
        canned = new Canned();
        canned.unreachable = "fixture host unreachable";
        KernelSource.transport = canned;
        String offline = fails(project, source, fresh(project.resolve("dest-offline")));
        expect(offline.contains("fixture host unreachable"), "Network outcome not named");
        expect(Arrays.equals(Files.readAllBytes(cache), foreign), "Offline failure changed cache");
        expect(list(cache.getParent()).size() == 1, "Offline failure left partial entries");
        expect(noStaging(project), "Offline failure left working trees");
    }

    /** A complete archive whose only difference is the content of one file. */
    private static byte[] foreignTreeArchive() throws Exception {
        return tarGz(
                List.of(
                        file("Makefile", 0644, "obj-y += can/\n"),
                        file("drivers/can/dev.c", 0644, "int can_dev(void) { return 1; }\n")));
    }

    /** Only remove archive candidates of the synthetic fixture, never the tool store. */
    private static void clean(Path cache) throws Exception {
        for (Path file : list(cache.getParent())) {
            String name = file.getFileName().toString();
            expect(
                    name.startsWith("kernel-source-") || name.startsWith(".kernel-source-"),
                    "Unexpected cache entry");
            Files.delete(file);
        }
    }

    /** Reads the empty destination directory fresh for one extract attempt. */
    private static Path fresh(Path destination) throws Exception {
        FilesSupport.removeOwnedTree(destination);
        Files.createDirectories(destination.getParent());
        Files.createDirectory(destination);

        return destination;
    }

    private static String fails(Path project, Map<String, Object> source, Path destination)
            throws Exception {
        try {
            KernelSource.extract(project, source, destination);
        } catch (Failure e) {
            expect(e.code.equals("KERNEL_SOURCE"), "Unexpected failure code " + e.code);

            return e.getMessage();
        }

        throw new AssertionError("Kernel source extract succeeded");
    }

    private static List<Path> list(Path directory) throws Exception {
        if (Files.notExists(directory)) {
            return List.of();
        }

        try (var entries = Files.list(directory)) {
            return entries.filter(p -> !p.getFileName().toString().equals("kernel-source.lock"))
                    .toList();
        }
    }

    /** Minimal ustar writer: 512-byte headers, padded contents and two zero blocks, gzipped. */
    static byte[] tarGz(List<Member> members) throws Exception {
        return tarGz(members, "ustar\0" + "00", "");
    }

    private static byte[] tarGz(List<Member> members, String signature, String prefix)
            throws Exception {
        return tarGz(members, signature, prefix, -1);
    }

    private static byte[] tarGz(
            List<Member> members, String signature, String prefix, long declared) throws Exception {
        var tar = new ByteArrayOutputStream();

        for (Member member : members) {
            byte[] header = new byte[512];
            byte[] name = member.name().getBytes(StandardCharsets.UTF_8);

            expect(name.length <= 100, "Fixture member name too long");
            System.arraycopy(name, 0, header, 0, name.length);
            octal(header, 100, 8, member.mode());
            octal(header, 108, 8, 0);
            octal(header, 116, 8, 0);
            octal(header, 124, 12, declared < 0 ? member.content().length : declared);
            octal(header, 136, 12, 0);
            header[156] = (byte) member.type();

            if (member.link() != null) {
                byte[] target = member.link().getBytes(StandardCharsets.UTF_8);

                System.arraycopy(target, 0, header, 157, target.length);
            }

            System.arraycopy(signature.getBytes(StandardCharsets.US_ASCII), 0, header, 257, 8);
            System.arraycopy(
                    prefix.getBytes(StandardCharsets.US_ASCII), 0, header, 345, prefix.length());

            long checksum = 0;

            for (int i = 148; i < 156; i++) {
                header[i] = ' ';
            }

            for (byte one : header) {
                checksum += one & 0xff;
            }

            byte[] digits = Long.toOctalString(checksum).getBytes(StandardCharsets.US_ASCII);

            expect(digits.length <= 6, "Fixture checksum overflows");
            System.arraycopy(digits, 0, header, 148, digits.length);
            header[148 + digits.length] = 0;
            header[149 + digits.length] = ' ';
            tar.write(header);

            if (member.link() == null && member.content().length > 0) {
                tar.write(member.content());
                int pad = (512 - member.content().length % 512) % 512;
                tar.write(new byte[pad]);
            }
        }

        tar.write(new byte[1024]);

        var gzip = new ByteArrayOutputStream();

        try (var out = new GZIPOutputStream(gzip)) {
            out.write(tar.toByteArray());
        }

        return gzip.toByteArray();
    }

    private static void octal(byte[] block, int offset, int width, long value) {
        byte[] digits = Long.toOctalString(value).getBytes(StandardCharsets.US_ASCII);

        expect(digits.length <= width - 1, "Fixture field overflows");
        Arrays.fill(block, offset, offset + width - 1, (byte) '0');
        System.arraycopy(digits, 0, block, offset + width - 1 - digits.length, digits.length);
    }
}

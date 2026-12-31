package com.voyemu.prepare;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermission;
import java.security.MessageDigest;
import java.time.Duration;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.regex.Pattern;

/**
 * Kernel source by commit. Gitiles archives embed the request time, so the archive bytes are not a
 * stable pin; the extracted tree is verified by its Git tree id and a SHA-256 content manifest.
 */
final class KernelSource {
    private static final long MAX_ARCHIVE_BYTES = 512L * 1024 * 1024;

    /** Transport-level attempts, oriented at the shared CMake downloader. */
    private static final int MAX_ATTEMPTS = 7;

    private static final Pattern HUNK =
            Pattern.compile("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@");

    /** One fetched source body; the declared size is Content-Length, negative when absent. */
    record Fetched(int status, long declared, long written) {}

    /** Writes the body of one URL to the target; tests replace it with canned responses. */
    interface Transport {
        Fetched fetch(URI url, Path target) throws Exception;
    }

    static volatile Transport transport = KernelSource::https;

    private KernelSource() {}

    /**
     * Unpacks the kernel source of the pins in {@code source} into a fresh {@code destination}. The
     * candidate archive comes from the canonical cache or the pinned URL, is unpacked into an
     * isolated working tree and verified against both pins before the cache accepts it; a damaged
     * cache entry is kept beside the cache and replaced by one fresh download.
     */
    static synchronized void extract(Path project, Map<String, Object> source, Path destination)
            throws Exception {
        // File locks serialize processes; synchronized prevents overlapping locks in this JVM.
        Path lock = Storage.confined(project, ".local/toolchains/kernel-source.lock");

        Files.createDirectories(lock.getParent());

        try (var channel =
                        FileChannel.open(
                                lock,
                                StandardOpenOption.CREATE,
                                StandardOpenOption.WRITE,
                                LinkOption.NOFOLLOW_LINKS);
                var ignored = channel.lock()) {
            // Gitiles timestamps vary: the tree content pin identifies this archive, not a URL
            // basename.
            String content = Json.str(source, "content_sha256");
            Failure.require(
                    content.matches("[0-9a-f]{64}"),
                    "KERNEL_SOURCE",
                    "Full kernel content pin required",
                    3);
            Path archive =
                    Storage.confined(
                            project, ".local/toolchains/kernel-source-" + content + ".tar.gz");
            // The kernel workspace may be on a separate case-sensitive volume.
            Path stage =
                    Files.createTempDirectory(destination.toAbsolutePath().getParent(), ".source-");

            try {
                Path tree = stage.resolve("tree");
                String mounted = KernelHostTools.mountedSources(project);

                if (mounted == null) {
                    prepare(source, archive, tree, KernelHostTools.scratch(project));
                } else {
                    Path input = Storage.confined(project, Json.str(source, "archive_file"));
                    Failure.require(
                            input.getParent().equals(Path.of(mounted))
                                    && input.toRealPath().equals(input)
                                    && Files.isRegularFile(input, LinkOption.NOFOLLOW_LINKS),
                            "KERNEL_SOURCE",
                            "Invalid mounted input",
                            3);
                    verify(source, input, tree);
                }

                Files.delete(destination);
                Files.move(tree, destination, StandardCopyOption.ATOMIC_MOVE);
            } finally {
                FilesSupport.removeOwnedTree(stage);
            }
        }
    }

    private static void prepare(Map<String, Object> source, Path archive, Path tree, Path scratch)
            throws Exception {
        boolean cached = Files.isRegularFile(archive, LinkOption.NOFOLLOW_LINKS);

        Failure.require(
                Files.notExists(archive, LinkOption.NOFOLLOW_LINKS)
                        || (cached && Files.getAttribute(archive, "unix:nlink").equals(1)),
                "KERNEL_SOURCE",
                "Ordinary kernel archive required",
                3);

        if (cached) {
            try {
                verify(source, archive, tree);

                return;
            } catch (Failure e) {
                if (!e.code.equals("KERNEL_SOURCE")) {
                    throw e;
                }

                FilesSupport.removeOwnedTree(tree);
            }
        }

        Files.createDirectories(scratch);
        Failure.require(
                Files.getFileStore(scratch).equals(Files.getFileStore(archive.getParent())),
                "KERNEL_SOURCE",
                "Same volume required for archive staging",
                3);
        Path job = Files.createTempDirectory(scratch, ".kernel-source-");

        try {
            Path candidate = download(source, job);
            verify(source, candidate, tree);
            Files.createDirectories(archive.getParent());

            if (cached) {
                // Keep the original intact until a verified replacement is ready.
                Path rejected =
                        archive.resolveSibling(
                                "."
                                        + archive.getFileName()
                                        + "."
                                        + UUID.randomUUID()
                                        + ".rejected");
                Files.move(archive, rejected);
            }

            Files.move(candidate, archive);
        } finally {
            FilesSupport.removeOwnedTree(job);
        }
    }

    /**
     * Checks the archive integrity and member paths, unpacks into a fresh tree and requires both
     * pins; throws with the failing stage instead of leaving a partial result.
     */
    private static void verify(Map<String, Object> source, Path archive, Path tree)
            throws Exception {
        checkSize(Files.size(archive), MAX_ARCHIVE_BYTES);
        KernelArchive.check(archive);
        Files.createDirectory(tree);

        try {
            KernelHostTools.command(
                    tree, null, "tar", "-xzf", archive.toString(), "-C", tree.toString());
        } catch (IOException e) {
            throw new Failure("KERNEL_HOST_TOOLS", "Cannot run tar: " + e.getMessage(), 3);
        }

        String[] identity = identity(tree);

        Failure.require(
                identity[0].equals(Json.str(source, "tree"))
                        && identity[1].equals(Json.str(source, "content_sha256")),
                "KERNEL_SOURCE",
                "Kernel source tree differs from its pins: tree "
                        + identity[0]
                        + ", content "
                        + identity[1]
                        + "; expected tree "
                        + Json.str(source, "tree")
                        + " of "
                        + Json.str(source, "url"),
                3);
    }

    /**
     * One download of the pinned URL within a bounded transport budget: 429, server errors, an
     * unreachable host and a truncated body are retried with a growing delay while every other
     * status and an oversized body stop immediately. The pins never change automatically.
     */
    private static Path download(Map<String, Object> source, Path job) throws Exception {
        URI url = URI.create(Json.str(source, "url"));

        Failure.require(
                "https".equals(url.getScheme()) && url.getUserInfo() == null,
                "KERNEL_SOURCE",
                "HTTPS source URL required",
                3);
        String reason = null;

        for (int attempt = 1; ; attempt++) {
            Path pending = job.resolve("candidate-" + attempt + ".partial");

            try {
                Fetched fetched = transport.fetch(url, pending);
                boolean incomplete =
                        fetched.declared() >= 0 && fetched.written() != fetched.declared();

                if (fetched.status() == 200 && fetched.written() > MAX_ARCHIVE_BYTES) {
                    throw new Failure(
                            "KERNEL_SOURCE", "Kernel source archive exceeds size limit", 3);
                }

                if (fetched.status() == 200 && !incomplete) {
                    return pending;
                }

                if (fetched.status() != 200 && fetched.status() != 429 && fetched.status() < 500) {
                    throw new Failure(
                            "KERNEL_SOURCE",
                            "Source download returned HTTP " + fetched.status(),
                            3);
                }

                reason =
                        fetched.status() == 200
                                ? "incomplete body of "
                                        + fetched.written()
                                        + " of "
                                        + fetched.declared()
                                        + " bytes"
                                : "HTTP " + fetched.status();
                Files.deleteIfExists(pending);
            } catch (IOException e) {
                reason = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
                Files.deleteIfExists(pending);
            }

            Failure.require(
                    attempt < MAX_ATTEMPTS,
                    "KERNEL_SOURCE",
                    "Source download failed after " + MAX_ATTEMPTS + " attempts, last: " + reason,
                    3);
            Thread.sleep(250L * attempt);
        }
    }

    private static Fetched https(URI url, Path target) throws Exception {
        HttpClient client =
                HttpClient.newBuilder()
                        .connectTimeout(Duration.ofSeconds(30))
                        .followRedirects(HttpClient.Redirect.NORMAL)
                        .build();
        var response =
                client.send(
                        HttpRequest.newBuilder(url)
                                .timeout(Duration.ofMinutes(30))
                                .header("User-Agent", "voyemu/1.0.0")
                                .GET()
                                .build(),
                        HttpResponse.BodyHandlers.ofInputStream());
        long declared = response.headers().firstValueAsLong("Content-Length").orElse(-1);
        long written = 0;

        try (InputStream input = response.body()) {
            if (response.statusCode() == 200) {
                checkSize(declared, MAX_ARCHIVE_BYTES);
                written = copyBody(input, target, MAX_ARCHIVE_BYTES);
            }
        }

        return new Fetched(response.statusCode(), declared, written);
    }

    private static void checkSize(long size, long limit) {
        Failure.require(
                size <= limit, "KERNEL_SOURCE", "Kernel source archive exceeds size limit", 3);
    }

    static long copyBody(InputStream input, Path target, long limit) throws IOException {
        checkSize(0, limit);
        long written = 0;
        byte[] buffer = new byte[128 * 1024];

        try (var output = Files.newOutputStream(target)) {
            while (true) {
                long remaining = limit - written;
                int n = input.read(buffer, 0, (int) Math.min(buffer.length - 1, remaining) + 1);

                if (n < 0) {
                    return written;
                }

                checkSize(n, remaining);
                written += n;
                output.write(buffer, 0, n);
            }
        }
    }

    /** Returns the Git tree id and the SHA-256 of the sorted "mode sha256 path" lines. */
    static String[] identity(Path root) throws Exception {
        var manifest = new ArrayList<String>();
        String tree = tree(root, "", manifest, new byte[64 * 1024]);

        manifest.sort(null);
        var digest = MessageDigest.getInstance("SHA-256");

        for (String line : manifest) {
            digest.update(line.getBytes(StandardCharsets.UTF_8));
        }

        return new String[] {tree, HexFormat.of().formatHex(digest.digest())};
    }

    private static String tree(Path directory, String prefix, List<String> manifest, byte[] buffer)
            throws Exception {
        List<Path> children;

        try (var list = Files.list(directory)) {
            children = new ArrayList<>(list.toList());
        }

        // Git orders entries by name bytes, with a trailing slash for directories.
        children.sort((a, b) -> {
            String x = gitName(a), y = gitName(b);

            return compareBytes(
                    x.getBytes(StandardCharsets.UTF_8), y.getBytes(StandardCharsets.UTF_8));
        });
        var entries = new ByteArrayOutputStream();

        for (Path child : children) {
            String name = child.getFileName().toString();
            String path = prefix + name;
            String mode;
            byte[] id;

            if (Files.isSymbolicLink(child)) {
                byte[] target =
                        Files.readSymbolicLink(child).toString().getBytes(StandardCharsets.UTF_8);
                mode = "120000";
                id = object("blob", target);
                manifest.add(mode + " " + sha256(target) + " " + path + "\n");
            } else if (Files.isDirectory(child, LinkOption.NOFOLLOW_LINKS)) {
                mode = "40000";
                id = HexFormat.of().parseHex(tree(child, path + "/", manifest, buffer));
            } else {
                Failure.require(
                        Files.isRegularFile(child, LinkOption.NOFOLLOW_LINKS),
                        "KERNEL_SOURCE",
                        "Unexpected source entry " + path,
                        3);
                boolean executable =
                        Files.getPosixFilePermissions(child)
                                .contains(PosixFilePermission.OWNER_EXECUTE);
                mode = executable ? "100755" : "100644";
                var blob = MessageDigest.getInstance("SHA-1");
                var content = MessageDigest.getInstance("SHA-256");
                long remaining = Files.size(child);
                blob.update(("blob " + remaining + "\0").getBytes(StandardCharsets.US_ASCII));

                try (var input = Files.newInputStream(child, LinkOption.NOFOLLOW_LINKS)) {
                    int n;

                    while ((n = input.read(buffer)) != -1) {
                        checkSize(n, remaining);
                        remaining -= n;
                        blob.update(buffer, 0, n);
                        content.update(buffer, 0, n);
                    }
                }

                Failure.require(remaining == 0, "KERNEL_SOURCE", "Truncated file " + path, 3);
                id = blob.digest();
                String hash = HexFormat.of().formatHex(content.digest());
                manifest.add(mode + " " + hash + " " + path + "\n");
            }

            entries.write((mode + " " + name + "\0").getBytes(StandardCharsets.UTF_8));
            entries.write(id);
        }

        return HexFormat.of().formatHex(object("tree", entries.toByteArray()));
    }

    private static String gitName(Path path) {
        String name = path.getFileName().toString();

        return Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS) ? name + "/" : name;
    }

    private static int compareBytes(byte[] a, byte[] b) {
        for (int i = 0; i < Math.min(a.length, b.length); i++) {
            int c = Integer.compare(a[i] & 0xff, b[i] & 0xff);

            if (c != 0) {
                return c;
            }
        }

        return Integer.compare(a.length, b.length);
    }

    private static byte[] object(String type, byte[] content) throws Exception {
        var digest = MessageDigest.getInstance("SHA-1");

        digest.update((type + " " + content.length + "\0").getBytes(StandardCharsets.US_ASCII));

        return digest.digest(content);
    }

    private static String sha256(byte[] content) throws Exception {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(content));
    }

    /**
     * Applies a unified diff whose hunks match exactly at their recorded or a shifted position;
     * fuzzy context and reversed patches are rejected.
     */
    static void patch(Path source, Path diff) throws IOException {
        List<String> lines = Files.readAllLines(diff, StandardCharsets.ISO_8859_1);
        int i = 0;

        while (i < lines.size()) {
            if (!lines.get(i).startsWith("--- ")) {
                i++;
                continue;
            }

            Failure.require(
                    i + 1 < lines.size() && lines.get(i + 1).startsWith("+++ b/"),
                    "KERNEL_PATCH",
                    "Malformed patch header in " + diff.getFileName(),
                    3);
            String target = lines.get(i + 1).substring(6);
            int tab = target.indexOf('\t');
            String name = tab < 0 ? target : target.substring(0, tab);
            Path file = Storage.confined(source, name);
            List<String> text =
                    new ArrayList<>(Files.readAllLines(file, StandardCharsets.ISO_8859_1));
            int shift = 0;
            i += 2;

            while (i < lines.size() && lines.get(i).startsWith("@@ ")) {
                var header = HUNK.matcher(lines.get(i));
                Failure.require(
                        header.find(),
                        "KERNEL_PATCH",
                        "Malformed hunk header in " + diff.getFileName(),
                        3);
                int start = Integer.parseInt(header.group(1));
                int oldCount = header.group(2) == null ? 1 : Integer.parseInt(header.group(2));
                int newCount = header.group(4) == null ? 1 : Integer.parseInt(header.group(4));
                i++;
                var before = new ArrayList<String>();
                var after = new ArrayList<String>();

                while (before.size() < oldCount || after.size() < newCount) {
                    Failure.require(
                            i < lines.size(),
                            "KERNEL_PATCH",
                            "Truncated hunk in " + diff.getFileName(),
                            3);
                    String line = lines.get(i++);

                    if (line.startsWith("\\")) {
                        continue;
                    }

                    char kind = line.isEmpty() ? ' ' : line.charAt(0);
                    Failure.require(
                            kind == ' ' || kind == '-' || kind == '+',
                            "KERNEL_PATCH",
                            "Malformed hunk in " + diff.getFileName(),
                            3);
                    String body = line.isEmpty() ? "" : line.substring(1);

                    if (kind != '+') {
                        before.add(body);
                    }

                    if (kind != '-') {
                        after.add(body);
                    }
                }

                int at = find(text, before, Math.max(0, start - 1 + shift));
                Failure.require(
                        at >= 0,
                        "KERNEL_PATCH",
                        diff.getFileName() + " does not apply to " + name,
                        3);
                text.subList(at, at + before.size()).clear();
                text.addAll(at, after);
                shift = at - (start - 1) + after.size() - before.size();
            }

            Files.writeString(file, String.join("\n", text) + "\n", StandardCharsets.ISO_8859_1);
        }
    }

    private static int find(List<String> text, List<String> block, int hint) {
        for (int distance = 0; distance <= text.size(); distance++) {
            for (int at : new int[] {hint - distance, hint + distance}) {
                if (at >= 0
                        && at + block.size() <= text.size()
                        && text.subList(at, at + block.size()).equals(block)) {
                    return at;
                }
            }
        }

        return -1;
    }
}

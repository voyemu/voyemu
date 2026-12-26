package com.voyemu.prepare;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.GZIPInputStream;
import java.util.zip.ZipException;

/** Preflight Gitiles tar records without relying on a host tar's human-readable listing. */
final class KernelArchive {
    private static final int BLOCK = 512;
    private static final byte[] ZERO = new byte[BLOCK];
    private static final String FORMAT = "Kernel source archive is not a complete tar.gz";

    // One Gitiles Linux source tree (goldfish or common), not a build or SDK. Allow
    // 100k source paths averaging 128 bytes plus directories and extended headers.
    record Limits(long tarBytes, long fileBytes, int records, int nameBytes) {}

    private static final Limits SOURCE = new Limits(2L << 30, 64L << 20, 160_000, 16 << 20);
    private static final int IMPLICIT_DIRECTORY = -1;
    private static final String VOLUME = "Kernel source exceeds expanded tar limit";
    private static final String COUNT = "Kernel source exceeds entry limit";
    private static final String NAMES = "Kernel source exceeds path limit";

    private KernelArchive() {}

    static void check(Path archive) throws IOException {
        check(archive, SOURCE);
    }

    static void check(Path archive, Limits limits) throws IOException {
        try (var file = Files.newInputStream(archive);
                var input = new BufferedInputStream(new GZIPInputStream(file, 65536))) {
            scan(input, limits);
        } catch (ZipException | EOFException | CharacterCodingException e) {
            throw new Failure("KERNEL_SOURCE", FORMAT + ": " + e.getMessage(), 3);
        }
    }

    private static void scan(InputStream input, Limits limits) throws IOException {
        long remaining = limits.tarBytes();
        int records = limits.records();
        int names = limits.nameBytes();
        var members = new HashMap<Path, Integer>();
        var links = new HashMap<Path, String>();
        var extended = new HashMap<String, String>();
        byte[] header = new byte[BLOCK];

        while (true) {
            require(remaining >= BLOCK, VOLUME);
            remaining -= BLOCK;
            require(input.readNBytes(header, 0, BLOCK) == BLOCK, FORMAT);

            if (Arrays.equals(header, ZERO)) {
                require(remaining >= BLOCK, VOLUME);
                remaining -= BLOCK;
                require(extended.isEmpty() && Arrays.equals(input.readNBytes(BLOCK), ZERO), FORMAT);

                // Count even trailing zero blocks while checking the gzip CRC and length.
                while (remaining >= BLOCK) {
                    int read = input.readNBytes(header, 0, BLOCK);

                    if (read == 0) {
                        break;
                    }

                    require(read == BLOCK && Arrays.equals(header, ZERO), FORMAT);
                    remaining -= BLOCK;
                }

                require(input.read() == -1, VOLUME);

                break;
            }

            require(records > 0, COUNT);
            records--;
            String prefix = checkHeader(header);
            long size = octal(header, 124, 12);
            long padding = (BLOCK - size % BLOCK) % BLOCK;
            require(size <= remaining && padding <= remaining - size, VOLUME);
            remaining -= size + padding;
            int type = header[156];

            if (type == 'x' || type == 'g' || type == 'L' || type == 'K') {
                readExtension(input, size, type, extended);
            } else {
                boolean file = type == '0' || type == 0;
                require(file || type == '5' || type == '2', "Unsupported archive type " + type);
                require(file || size == 0, FORMAT);
                require(size <= limits.fileBytes(), "Kernel source exceeds file size limit");
                Path path = memberPath(header, prefix, extended.remove("path"));
                names = register(members, path, type, limits.records(), names);

                if (type == '2') {
                    String link = extended.remove("linkpath");
                    String target = link == null ? text(header, 157, 100) : link;
                    names = charge(names, target);
                    links.put(path, target);
                }

                require(extended.isEmpty(), FORMAT);
                input.skipNBytes(size);
            }

            input.skipNBytes(padding);
        }

        links.forEach((path, target) -> checkLink(path, target, links));
    }

    // Count directories created implicitly by tar, even if their own headers come later.
    private static int register(
            Map<Path, Integer> members, Path path, int type, int limit, int names) {
        Integer previous = members.put(path, type);

        if (previous != null) {
            require(previous == IMPLICIT_DIRECTORY && type == '5', "Unsafe archive member " + path);

            return names;
        }

        require(members.size() <= limit, COUNT);
        names = charge(names, path.toString());

        for (Path parent = path.getParent(); parent != null; parent = parent.getParent()) {
            Integer existing = members.putIfAbsent(parent, IMPLICIT_DIRECTORY);

            if (existing != null) {
                require(
                        existing == '5' || existing == IMPLICIT_DIRECTORY,
                        "Unsafe archive member " + path);
                break;
            }

            require(members.size() <= limit, COUNT);
            names = charge(names, parent.toString());
        }

        return names;
    }

    private static int charge(int remaining, String name) {
        int bytes = name.getBytes(StandardCharsets.UTF_8).length;

        require(bytes <= 512 && bytes <= remaining, NAMES);

        return remaining - bytes;
    }

    /** Only POSIX ustar uses bytes 345..499 as a path prefix. */
    private static String checkHeader(byte[] header) throws IOException {
        long checksum = octal(header, 148, 8);

        Arrays.fill(header, 148, 156, (byte) ' ');
        int sum = 0;

        for (byte b : header) {
            sum += b & 255;
        }

        require(sum == checksum, FORMAT);
        String signature = new String(header, 257, 8, StandardCharsets.US_ASCII);

        if (signature.equals("ustar\0" + "00")) {
            return text(header, 345, 155);
        }

        require(signature.equals("ustar  \0"), "Unsupported tar header");

        // Old GNU stores optional octal access/change times here, not a prefix.
        for (int offset : new int[] {345, 357}) {
            String time = new String(header, offset, 12, StandardCharsets.US_ASCII);
            require(time.matches("[ 0-7]*[ \\x00]*"), "Unsupported GNU header");
        }

        // No multi-volume or sparse fields are supported for source entries.
        for (int i = 369; i < 500; i++) {
            require(header[i] == 0, "Unsupported GNU header");
        }

        return "";
    }

    private static void readExtension(
            InputStream input, long size, int type, Map<String, String> extended)
            throws IOException {
        require(size > 0 && size <= 65536, FORMAT);
        byte[] data = input.readNBytes((int) size);
        require(data.length == size, FORMAT);

        if (type == 'L' || type == 'K') {
            require(data[data.length - 1] == 0, FORMAT);
            String key = type == 'L' ? "path" : "linkpath";
            require(extended.put(key, text(data, 0, data.length)) == null, FORMAT);
        } else {
            pax(data, type == 'g', extended);
        }
    }

    private static Path memberPath(byte[] header, String prefix, String name) throws IOException {
        if (name == null) {
            name = (prefix.isEmpty() ? "" : prefix + "/") + text(header, 0, 100);
        }

        require(name.getBytes(StandardCharsets.UTF_8).length <= 512, NAMES);
        Path path = Path.of(name).normalize();
        require(path.getNameCount() <= 32, NAMES);
        require(
                !name.isEmpty()
                        && !path.isAbsolute()
                        && !name.contains("\\")
                        && !Arrays.asList(name.split("/")).contains("..")
                        && (header[156] == '5'
                                || (!path.toString().isEmpty() && !name.endsWith("/"))),
                "Unsafe archive member " + name);

        return path;
    }

    // Resolve relative targets component by component: a preceding link changes what '..' means.
    private static void checkLink(Path path, String target, Map<Path, String> links) {
        Path base = path.getParent() == null ? Path.of("") : path.getParent();
        var pending = new ArrayDeque<String>();
        int hops = 0;

        while (true) {
            require(
                    ++hops <= 40
                            && !target.isEmpty()
                            && !target.startsWith("/")
                            && !target.contains("\\"),
                    "Unsafe archive link " + path);
            String[] parts = target.split("/", 0);

            for (int i = parts.length - 1; i >= 0; i--) {
                pending.addFirst(parts[i]);
            }

            while (!pending.isEmpty()) {
                Path next = base.resolve(pending.removeFirst()).normalize();
                require(!next.startsWith(".."), "Unsafe archive link " + path);

                if (links.containsKey(next)) {
                    target = links.get(next);
                    break;
                }

                base = next;

                if (pending.isEmpty()) {
                    return;
                }
            }
        }
    }

    /** PAX lengths count bytes, including the decimal length, space and final newline. */
    private static void pax(byte[] data, boolean global, Map<String, String> extended)
            throws IOException {
        for (int start = 0; start < data.length; ) {
            int i = start;
            int length = 0;

            while (i < data.length && data[i] >= '0' && data[i] <= '9') {
                length = length * 10 + data[i++] - '0';
                require(length <= data.length - start, FORMAT);
            }

            int end = start + length;
            require(i + 2 < end && data[i] == ' ' && data[end - 1] == '\n', FORMAT);
            require(data[end - 2] != 0, FORMAT);
            String field = text(data, i + 1, end - i - 2);
            int equals = field.indexOf('=');
            require(equals > 0, FORMAT);
            String key = field.substring(0, equals);

            switch (key) {
                case "path", "linkpath" ->
                        require(
                                !global && extended.put(key, field.substring(equals + 1)) == null,
                                FORMAT);
                case "mtime", "atime", "ctime", "comment", "uid", "gid", "uname", "gname" -> {}
                default ->
                        throw new Failure(
                                "KERNEL_SOURCE", "Unsupported archive attribute " + key, 3);
            }

            start = end;
        }
    }

    private static String text(byte[] bytes, int start, int width) throws IOException {
        int end = start;

        while (end < start + width && bytes[end] != 0) {
            end++;
        }

        for (int i = end; i < start + width; i++) {
            require(bytes[i] == 0, FORMAT);
        }

        return StandardCharsets.UTF_8
                .newDecoder()
                .decode(ByteBuffer.wrap(bytes, start, end - start))
                .toString();
    }

    private static long octal(byte[] data, int start, int width) throws IOException {
        while (width > 0 && (data[start + width - 1] == ' ' || data[start + width - 1] == 0)) {
            width--;
        }

        String digits = text(data, start, width).stripLeading();

        require(!digits.isEmpty(), FORMAT);
        long value = 0;

        for (int i = 0; i < digits.length(); i++) {
            int digit = digits.charAt(i) - '0';
            require(digit >= 0 && digit < 8, FORMAT);
            value = value * 8 + digit;
        }

        return value;
    }

    private static void require(boolean condition, String message) {
        Failure.require(condition, "KERNEL_SOURCE", message, 3);
    }
}

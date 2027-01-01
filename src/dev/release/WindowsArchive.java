// Builds a Windows distribution from the Runtime install and the exact blobs of the CI commit.
import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.ZoneOffset;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.HexFormat;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.regex.Pattern;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

final class WindowsArchive {
    private static final List<String> TEXTS =
            List.of(
                    "README.md",
                    "README.ru.md",
                    "LICENSE",
                    "SECURITY.md",
                    "SECURITY.ru.md",
                    "CHANGELOG.md",
                    "CHANGELOG.ru.md");
    private static final Set<String> VENDOR =
            Set.of("LICENSE.txt", "LICENSE.MIT", "miniz-LICENSE.txt");

    private static void require(boolean valid, String message) throws IOException {
        if (!valid) {
            throw new IOException(message);
        }
    }

    private static String git(String... args) throws Exception {
        var command = new ProcessBuilder("git");

        command.command().addAll(List.of(args));
        Process process = command.redirectError(ProcessBuilder.Redirect.INHERIT).start();
        byte[] bytes = process.getInputStream().readAllBytes();
        require(process.waitFor() == 0, "Failed: " + command.command());

        return new String(bytes, StandardCharsets.UTF_8);
    }

    private static Map<String, String> sources(String revision) throws Exception {
        Map<String, String> paths = new HashMap<>();

        for (String text : TEXTS) {
            paths.put(text, text);
        }

        for (String name :
                List.of(
                        "SDL3.txt",
                        "SDL3-bundled.txt",
                        "lzokay.txt",
                        "zstd.txt",
                        "stb.txt",
                        "curl-ISC.txt",
                        "nghttp2-sfparse.txt")) {
            paths.put("notices/" + name, "src/licenses/" + name);
        }

        for (String name : List.of("curl-COPYING", "nghttp2-COPYING", "mbedtls-LICENSE")) {
            paths.put("notices/" + name, "src/app/api/licenses/" + name);
        }

        paths.put("notices/LICENSE", "LICENSE");
        paths.put("notices/dependencies.lock.json", "src/app/dependencies.lock.json");
        paths.put("notices/aosp-adb-NOTICES.txt", "src/app/third_party/aosp_adb/NOTICES.txt");
        var names = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
        String tree = git("ls-tree", "-rz", revision, "--", "profiles");
        require(!tree.isEmpty(), "No tracked profiles");

        for (String entry : tree.split("\0")) {
            String path = entry.substring(entry.indexOf('\t') + 1);
            require(
                    entry.startsWith("100644 blob ")
                            && path.matches("profiles/[a-zA-Z0-9_./+-]+")
                            && names.add(path),
                    "Unsupported profile entry: " + entry);
            paths.put(path, path);
        }

        return paths;
    }

    // Keep one Git process for the whole catalog. Read each response before sending the next
    // request.
    private static byte[] blob(Process process, InputStream input, String spec) throws IOException {
        var request = process.getOutputStream();

        request.write((spec + "\n").getBytes(StandardCharsets.UTF_8));
        request.flush();
        StringBuilder header = new StringBuilder();

        for (int next = input.read(); next != '\n'; next = input.read()) {
            require(next >= 0, "Missing blob: " + spec);
            header.append((char) next);
        }

        String[] fields = header.toString().split(" ");
        require(fields.length == 3 && fields[1].equals("blob"), "Expected blob: " + spec);
        byte[] bytes = input.readNBytes(Integer.parseInt(fields[2]));
        require(input.read() == '\n', "Truncated blob: " + spec);

        return bytes;
    }

    private static byte[] runtime(Path file) throws IOException {
        require(
                Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) && Files.size(file) > 0,
                "Invalid Runtime file: " + file);

        return Files.readAllBytes(file);
    }

    private static String digest(byte[] bytes) throws Exception {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }

    private static Map<String, byte[]> contents(String revision, Path stage, List<String> licenses)
            throws Exception {
        Map<String, byte[]> files =
                new TreeMap<>(Comparator.comparing(path -> path.replace('/', '\0')));
        var paths = sources(revision);
        var notices = new HashSet<String>();
        var process =
                new ProcessBuilder("git", "cat-file", "--batch")
                        .redirectError(ProcessBuilder.Redirect.INHERIT)
                        .start();

        try (var input = new BufferedInputStream(process.getInputStream())) {
            for (var entry : paths.entrySet()) {
                String name = entry.getKey();
                byte[] bytes = blob(process, input, revision + ":" + entry.getValue());

                if (name.startsWith("notices/")) {
                    notices.add(name.substring("notices/".length()));
                    byte[] installed = runtime(stage.resolve(name));
                    require(
                            Arrays.equals(installed, bytes)
                                    || Arrays.equals(
                                            installed,
                                            new String(bytes, StandardCharsets.UTF_8)
                                                    .replace("\n", "\r\n")
                                                    .getBytes(StandardCharsets.UTF_8)),
                            "Wrong notice: " + name);
                }

                files.put(name, bytes);
            }

            process.getOutputStream().close();
            require(process.waitFor() == 0, "Git batch failed");
        } finally {
            process.destroy();
        }

        var missing = new HashSet<>(VENDOR);

        for (String pin : licenses) {
            String[] parts = pin.split("=");
            require(parts.length == 2 && missing.remove(parts[0]), "Unexpected vendor pin: " + pin);
            notices.add(parts[0]);
            String name = "notices/" + parts[0];
            byte[] bytes = runtime(stage.resolve(name));
            require(digest(bytes).equals(parts[1]), "Wrong vendor license: " + name);
            files.put(name, bytes);
        }

        require(missing.isEmpty(), "Missing license pins: " + missing);

        try (var installed = Files.list(stage.resolve("notices"))) {
            require(
                    installed
                            .map(path -> path.getFileName().toString())
                            .sorted()
                            .toList()
                            .equals(notices.stream().sorted().toList()),
                    "Unexpected Runtime notices");
        }

        files.put("voyemu.exe", runtime(stage.resolve("voyemu.exe")));

        return files;
    }

    private static byte[] pack(Map<String, byte[]> files, String prefix, LocalDateTime time)
            throws IOException {
        var bytes = new ByteArrayOutputStream();

        try (var zip = new ZipOutputStream(bytes)) {
            zip.setLevel(Deflater.BEST_COMPRESSION);

            for (var file : files.entrySet()) {
                var entry = new ZipEntry(prefix + file.getKey());
                // The JDK treats exactly 1980-01-01 00:00:00 as a pre-1980 sentinel and adds a
                // zone-dependent timestamp. The other second of the same DOS tick avoids it.
                entry.setTimeLocal(time.plusSeconds(1));
                zip.putNextEntry(entry);
                zip.write(file.getValue());
                zip.closeEntry();
            }
        }

        // ZipOutputStream has no Unix mode setter. Set only the creator OS and external
        // attributes of our own classic ZIP, refusing ZIP64 and unexpected record layouts.
        var data = ByteBuffer.wrap(bytes.toByteArray()).order(ByteOrder.LITTLE_ENDIAN);
        int end = data.limit() - ZipFile.ENDHDR;
        require(
                data.getInt(end) == ZipFile.ENDSIG
                        && Short.toUnsignedInt(data.getShort(end + ZipFile.ENDTOT)) == files.size(),
                "Unexpected ZIP footer");
        int offset = data.getInt(end + ZipFile.ENDOFF);

        for (String name : files.keySet()) {
            require(
                    data.getInt(offset) == ZipFile.CENSIG
                            && data.getShort(offset + ZipFile.CENEXT) == 0
                            && data.getShort(offset + ZipFile.CENCOM) == 0,
                    "Unexpected ZIP directory: " + name);
            data.put(offset + ZipFile.CENVEM + 1, (byte) 3);
            data.putInt(
                    offset + ZipFile.CENATX, (name.equals("voyemu.exe") ? 0100755 : 0100644) << 16);
            offset += ZipFile.CENHDR + Short.toUnsignedInt(data.getShort(offset + ZipFile.CENNAM));
        }

        require(offset == end, "Unexpected ZIP directory length");

        return data.array();
    }

    private static void verify(
            Path file, Map<String, byte[]> files, String prefix, LocalDateTime time)
            throws IOException {
        try (var zip = new ZipFile(file.toFile())) {
            var entries = zip.entries();

            for (var expected : files.entrySet()) {
                String name = prefix + expected.getKey();
                var entry = entries.nextElement();
                require(
                        name.equals(entry.getName())
                                && time.equals(entry.getTimeLocal())
                                && entry.getMethod() == ZipEntry.DEFLATED,
                        "Wrong ZIP entry: " + name);

                try (var input = zip.getInputStream(entry)) {
                    require(
                            Arrays.equals(input.readAllBytes(), expected.getValue()),
                            "Wrong ZIP content: " + name);
                }
            }

            require(!entries.hasMoreElements(), "Extra ZIP entries");
        }
    }

    private static String setting(String cmake, String key) throws IOException {
        var match =
                Pattern.compile("(?m)^set\\(VOYEMU_" + key + " \"([^\"]*)\"\\)$").matcher(cmake);

        require(match.find(), "Missing " + key);

        return match.group(1);
    }

    public static void main(String[] args) throws Exception {
        String revision = args[0];
        String cmake = git("show", revision + ":src/app/CMakeLists.txt");
        String version = setting(cmake, "VERSION");
        String release = System.getenv("RELEASE_VERSION");
        boolean publishing = release != null && !release.isEmpty();

        require(
                version.matches("[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.]+)?")
                        && (!publishing || version.equals(release)),
                "Unexpected Windows version: " + version);
        String date = setting(cmake, "RELEASE_DATE");
        require(!publishing || !date.isEmpty(), "Undated release");
        String epoch = System.getenv("SOURCE_DATE_EPOCH");

        if (date.isEmpty() && (epoch == null || epoch.isEmpty())) {
            epoch = git("show", "-s", "--format=%ct", revision).strip();
        }

        LocalDateTime time =
                epoch == null || epoch.isEmpty()
                        ? LocalDate.parse(date).atStartOfDay()
                        : LocalDateTime.ofInstant(
                                Instant.ofEpochSecond(Long.parseLong(epoch) & ~1L), ZoneOffset.UTC);
        require(time.getYear() >= 1980 && time.getYear() <= 2107, "Invalid DOS time: " + time);
        var files = contents(revision, Path.of(args[1]), List.of(args).subList(3, args.length));
        String name = "voyemu-" + version;
        String prefix = name + "/";
        byte[] bytes = pack(files, prefix, time);
        require(
                Arrays.equals(bytes, pack(files, prefix, time)),
                "Windows ZIP differs between runs");
        Path output = Files.createDirectory(Path.of(args[2]));
        Path file = Files.write(output.resolve(name + "-windows-x64.zip"), bytes);
        verify(file, files, prefix, time);
        String sum = digest(bytes) + "  " + file.getFileName() + "\n";
        Files.writeString(output.resolve(file.getFileName() + ".sha256"), sum);
        System.out.println(
                revision + ": two identical ZIPs, " + files.size() + " entries at " + time);
        System.out.print(sum);
    }
}

import static java.nio.charset.StandardCharsets.UTF_8;

import java.io.ByteArrayInputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HexFormat;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.concurrent.TimeUnit;
import java.util.zip.ZipFile;

@SuppressWarnings("DefaultPackage")
class AssetProtocol {
    static final String WINDOWS = "qnx-host-windows-x64",
            MAC = "qnx-host-macos-arm64",
            LINUX = "qnx-host-linux-x64",
            SUMS = "SHA256SUMS";
    static final String SHA = "[0-9a-f]{40}", HASH = "[0-9a-f]{64}";
    static final Path HERE = Path.of("").toAbsolutePath();
    static final long MAX = 2_147_483_647L;

    static void require(boolean ok, String what) {
        if (!ok) {
            throw new IllegalStateException(what);
        }
    }

    static String valid(String value, String pattern) {
        require(value != null && value.matches(pattern), "Invalid field: " + pattern);

        return value;
    }

    static String name(String value) {
        return valid(value, "[a-zA-Z0-9_][a-zA-Z0-9._+-]{0,199}");
    }

    static Map<?, ?> map(Object o) {
        return (Map<?, ?>) o;
    }

    static Object field(Object o, String... keys) {
        for (String key : keys) {
            o = Objects.requireNonNull(map(o).get(key), key);
        }

        return o;
    }

    static String text(Object o, String... keys) {
        Object v = field(o, keys);

        return v instanceof AssetPins.Literal l ? l.text() : (String) v;
    }

    static String hash(InputStream data) throws Exception {
        try (var in = new DigestInputStream(data, MessageDigest.getInstance("SHA-256"))) {
            in.transferTo(OutputStream.nullOutputStream());

            return HexFormat.of().formatHex(in.getMessageDigest().digest());
        }
    }

    static String digest(Path file) throws Exception {
        return hash(Files.newInputStream(file));
    }

    static String hash(String s) throws Exception {
        return hash(new ByteArrayInputStream(s.getBytes(UTF_8)));
    }

    static ProcessBuilder command(Path root, String... args) {
        var p =
                new ProcessBuilder(args)
                        .directory(root.toFile())
                        .redirectError(ProcessBuilder.Redirect.INHERIT);
        var env = p.environment();

        if (System.getProperty("os.name").equals("Mac OS X")) {
            env.put("TMPDIR", System.getProperty("java.io.tmpdir"));
        }

        env.keySet()
                .removeIf(k ->
                        k.startsWith("GIT_")
                                || k.startsWith("GH_")
                                || k.startsWith("GITHUB_")
                                || k.startsWith("JAVA_TOOL"));
        env.putAll(
                Map.of(
                        "GIT_CONFIG_GLOBAL",
                        "/dev/null",
                        "GIT_CONFIG_NOSYSTEM",
                        "1",
                        "GIT_NO_REPLACE_OBJECTS",
                        "1",
                        "GIT_TERMINAL_PROMPT",
                        "0"));

        return p;
    }

    static void finish(Process p, String task) throws Exception {
        try {
            require(p.waitFor(180, TimeUnit.MINUTES) && p.exitValue() == 0, "Failed: " + task);
        } finally {
            if (p.isAlive()) {
                p.descendants().forEach(ProcessHandle::destroyForcibly);
                p.destroyForcibly();
            }
        }
    }

    static String run(ProcessBuilder pb) throws Exception {
        var path = Files.createTempFile("assets-", ".out");

        try {
            finish(pb.redirectOutput(path.toFile()).start(), pb.command().getFirst());
            require(Files.size(path) < 64L << 20, "Response limit");

            return Files.readString(path).stripTrailing();
        } finally {
            Files.delete(path);
        }
    }

    static String run(Path root, String... args) throws Exception {
        return run(command(root, args));
    }

    static void file(ProcessBuilder pb, Path path) throws Exception {
        require(!Files.exists(path, LinkOption.NOFOLLOW_LINKS), "Output exists");
        finish(pb.redirectOutput(path.toFile()).start(), pb.command().getFirst());
    }

    static String git(Path root, String... args) throws Exception {
        var cmd = new ArrayList<>(List.of("git"));

        cmd.addAll(List.of(args));

        return run(root, cmd.toArray(String[]::new));
    }

    static void clean(Path root, String sha) throws Exception {
        require(
                git(root, "rev-parse", "HEAD").equals(sha)
                        && git(root, "status", "--porcelain", "--untracked-files=all").isEmpty(),
                "Not clean S");
    }

    static void checkout(Path root, String sha) throws Exception {
        for (String line : git(root, "ls-tree", "-r", sha).split("\n")) {
            require(
                    line.startsWith("100644 blob ") || line.startsWith("100755 blob "),
                    "Unsupported mode");
        }

        git(root, "checkout", "-q", "--detach", sha);
        clean(root, sha);
    }

    record Kind(
            String id,
            String key,
            String pinned,
            Map<String, String> pins,
            Set<String> files,
            String notes) {
        String tag() {
            return id + "-" + key.substring(0, 8);
        }

        boolean host() {
            return id.startsWith("qnx-host-");
        }

        String set() {
            return switch (id) {
                case "android-native",
                        "android-java",
                        "java-runtime",
                        "java-helper",
                        "e2fs-helpers",
                        "qnx-guest",
                        LINUX,
                        MAC,
                        WINDOWS ->
                        "linux";
                case "uncrustify" -> id;
                default -> valid(id, "kernel-[a-z0-9_-]+");
            };
        }
    }

    static Kind kind(Path root, AssetPins tool, String id) throws Exception {
        name(id);
        var def = tool.definition(id);
        String tag = name(tool.release(id));
        var pins = new TreeMap<String, String>();
        var all = new TreeSet<String>();
        var folded = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
        folded.add(SUMS);

        for (var pin : tool.pins(AssetPins.read(root.resolve(AssetPins.TOOLCHAIN)), id)) {
            String file = name(AssetPins.file(pin));
            require(
                    folded.add(file)
                            && text(pin, "url").equals(AssetPins.RELEASES + tag + "/" + file),
                    "Duplicate or foreign pin");
            pins.put(file, valid(text(pin, "sha256"), HASH));
            all.add(file);
        }

        require(!pins.isEmpty(), "No pins");

        if (def.get("extra") instanceof List<?> list) {
            for (Object obj : list) {
                var file = name((String) obj);
                require(folded.add(file), "Duplicate extra");
                all.add(file);
            }
        }

        var k = new Kind(id, valid(tool.key(id), HASH), tag, pins, all, text(def, "notes"));
        k.set();
        require(id.startsWith("kernel-") == def.containsKey("kernel"), "Kernel recipe");

        return k;
    }

    static List<Kind> plan(Path root) throws Exception {
        require(
                text(AssetPins.read(root.resolve(AssetPins.KINDS)), "schema").equals("1"),
                "Catalog version");
        var tool = new AssetPins(root);
        var result = new ArrayList<Kind>();

        for (String id : tool.kindNames()) {
            result.add(kind(root, tool, id));
        }

        return result;
    }

    static List<Path> files(Path dir) throws IOException {
        require(Files.isDirectory(dir, LinkOption.NOFOLLOW_LINKS), "Not directory");

        try (var stream = Files.walk(dir)) {
            return stream.filter(p -> !Files.isDirectory(p, LinkOption.NOFOLLOW_LINKS))
                    .sorted()
                    .toList();
        }
    }

    static Path child(Path root, String key) {
        for (String part : key.split("/", -1)) {
            name(part);
        }

        return root.resolve(key);
    }

    static void regular(Path p) throws Exception {
        require(
                Files.isRegularFile(p, LinkOption.NOFOLLOW_LINKS)
                        && Files.size(p) > 0
                        && Files.size(p) <= MAX,
                "Bad file " + p.getFileName());
    }

    static Map<String, String> manifest(Path dir, Set<String> expected) throws Exception {
        var sums = new TreeMap<String, String>();

        for (Path p : files(dir)) {
            regular(p);
            String n = name(dir.relativize(p).toString());
            require(expected.contains(n), "Extra " + n);
            sums.put(n, digest(p));
        }

        try (var entries = Files.list(dir)) {
            require(
                    sums.keySet().equals(expected) && entries.count() == expected.size(),
                    "Incomplete output");
        }

        return sums;
    }

    static String sums(Map<String, String> hashes) {
        var result = new StringBuilder();

        new TreeMap<>(hashes)
                .forEach((file, sha) -> result.append(sha).append("  ").append(file).append('\n'));

        return result.toString();
    }

    static String receipt(Kind k, String commit, String pins, Map<String, String> files)
            throws Exception {
        return hash(
                "installed-v2\n"
                        + k.id()
                        + "\n"
                        + k.key()
                        + "\n"
                        + commit
                        + "\n"
                        + pins
                        + "\n"
                        + sums(files));
    }

    static void compare(Kind k, Path a, Path b) throws Exception {
        var first = manifest(a, k.files);
        var second = manifest(b, k.files);

        for (String n : first.keySet()) {
            Path x = a.resolve(n), y = b.resolve(n);
            require(
                    Files.getPosixFilePermissions(x).equals(Files.getPosixFilePermissions(y))
                            && first.get(n).equals(second.get(n))
                            && Files.mismatch(x, y) == -1,
                    "Copies differ: " + n);
        }
    }

    static void send(DataOutputStream out, Path root) throws Exception {
        var list = files(root);

        out.writeInt(list.size());

        for (Path file : list) {
            regular(file);
            out.writeUTF(root.relativize(file).toString());
            out.writeBoolean(Files.isExecutable(file));
            out.writeLong(Files.size(file));
            out.writeUTF(digest(file));
            Files.copy(file, out);
        }

        out.flush();
    }

    static void receive(DataInputStream in, Path root) throws Exception {
        int count = in.readInt();

        require(count >= 0 && count <= 4096, "File count");
        long budget = 8L << 30;
        var seen = new TreeSet<String>(String.CASE_INSENSITIVE_ORDER);

        for (int i = 0; i < count; i++) {
            String key = in.readUTF();
            Path f = child(root, key);
            boolean exec = in.readBoolean();
            long length = in.readLong();
            String sha = valid(in.readUTF(), HASH);
            require(
                    seen.add(key) && length > 0 && length <= MAX && (budget -= length) >= 0,
                    "Bad frame");
            Files.createDirectories(f.getParent());

            try (var out = Files.newOutputStream(f, StandardOpenOption.CREATE_NEW)) {
                byte[] buf = new byte[65536];

                while (length > 0) {
                    int n = (int) Math.min(buf.length, length);
                    in.readFully(buf, 0, n);
                    out.write(buf, 0, n);
                    length -= n;
                }
            }

            require(
                    digest(f).equals(sha) && (!exec || f.toFile().setExecutable(true, true)),
                    "Transport mismatch");
        }
    }

    static void unzip(Path zip, Path dir) throws Exception {
        try (var z = new ZipFile(zip.toFile())) {
            var seen = new TreeSet<String>(String.CASE_INSENSITIVE_ORDER);
            long budget = 1L << 30;
            require(z.size() > 0 && z.size() < 30000, "ZIP size");

            for (var e : Collections.list(z.entries())) {
                String n = e.getName();

                if (e.isDirectory()) {
                    n = n.substring(0, n.length() - 1);
                }

                Path file = child(dir, n);
                require(
                        seen.add(n) && e.getSize() >= 0 && (budget -= e.getSize()) >= 0,
                        "ZIP entry");

                if (!e.isDirectory()) {
                    Files.createDirectories(file.getParent());

                    try (var in = z.getInputStream(e);
                            var out = Files.newOutputStream(file, StandardOpenOption.CREATE_NEW)) {
                        byte[] buf = new byte[65536];
                        long remaining = e.getSize();
                        var crc = new java.util.zip.CRC32();

                        for (int r; (r = in.read(buf)) != -1; ) {
                            require((remaining -= r) >= 0, "ZIP overflow");
                            crc.update(buf, 0, r);
                            out.write(buf, 0, r);
                        }

                        require(
                                remaining == 0 && crc.getValue() == e.getCrc(),
                                "ZIP truncated or damaged");
                    }
                }
            }
        }
    }
}

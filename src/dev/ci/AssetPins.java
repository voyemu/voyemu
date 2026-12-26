// Computes the input keys of the assets that CI builds and publishes; compares and sets their pins.
// Usage: java src/dev/ci/AssetPins.java PROJECT-ROOT key [KIND...]
//        java src/dev/ci/AssetPins.java PROJECT-ROOT check KIND DIRECTORY
//        java src/dev/ci/AssetPins.java PROJECT-ROOT write KIND DIRECTORY TAG
//        java src/dev/ci/AssetPins.java PROJECT-ROOT release KIND
//        java src/dev/ci/AssetPins.java PROJECT-ROOT local [KIND...]
// key prints "<kind><TAB><key>" for each KIND of src/dev/ci/assets.json, or for every kind. The key
// is the SHA-256 of the kind name, of src/app/toolchain.json without the url and sha256 members of
// the published asset pins that "outputs" names, and of the Git blob ID of every file that the
// "inputs" pathspecs of the file and of the kind select among the tracked and untracked, not
// ignored files of the working tree. A key changes with every input of the recipe and never with a
// pin of an output, and equal trees give equal keys on every host; Git applies the attributes of
// each path, so a checkout with converted line endings gives the key of the commit.
//
// DIRECTORY, relative to PROJECT-ROOT unless absolute, holds the files that a recipe built. Every
// {url, sha256} pin below the "pins" sections of a kind names a built file of DIRECTORY by the last
// part of its URL, and every file of DIRECTORY except SHA256SUMS and the "extra" files of the kind
// has a pin; otherwise the command exits with 2. check exits with 0 when every pin has the SHA-256
// of its file and with 1 when one differs. write points every pin at its file in the release TAG of
// voyemu/voyemu-deps with the SHA-256 of the build and writes the file in the format of jq
// --indent 4. release prints the one release of voyemu/voyemu-deps that the pins of KIND name. A
// kind with a "descriptor", an extra file that the recipe writes with the JSON object of the one
// pin of the kind, also differs when a member of that object other than url differs from the pin,
// and write replaces the members of the pin with those of the object.
//
// local pins the files that the recipe of each KIND built into .local/build/<kind>/asset to the
// release <kind>-<key8> that CI will publish for them, unless the files match their pins, and
// lists the files in .local/build/assets/SHA256SUMS, from which the launcher of the source checkout
// takes them; without a KIND it removes that list.

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.regex.Pattern;
import java.util.stream.Stream;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class AssetPins {
    static final String KINDS = "src/dev/ci/assets.json";
    static final String TOOLCHAIN = "src/app/toolchain.json";
    static final String LOCAL = ".local/build/assets/SHA256SUMS";
    static final String RELEASES = "https://github.com/voyemu/voyemu-deps/releases/download/";

    private final Path root;
    private final Map<?, ?> kinds;

    AssetPins(Path root) throws IOException {
        this.root = root;
        this.kinds = object(read(root.resolve(KINDS)), "kinds");
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 2) {
            usage();
        }

        AssetPins pins = new AssetPins(Path.of(args[0]).toRealPath());
        List<String> rest = List.of(args).subList(2, args.length);

        switch (args[1]) {
            case "key" -> {
                for (String kind : rest.isEmpty() ? pins.kindNames() : rest) {
                    System.out.println(kind + "\t" + pins.key(kind));
                }
            }
            case "check" -> {
                if (rest.size() != 2) {
                    usage();
                }

                List<String> differing =
                        pins.differing(rest.get(0), pins.root.resolve(rest.get(1)));

                if (!differing.isEmpty()) {
                    System.out.println(
                            rest.get(0) + " differs from its pins: " + String.join(" ", differing));
                    System.exit(1);
                }

                System.out.println(rest.get(0) + " matches its pins");
            }
            case "write" -> {
                if (rest.size() != 3) {
                    usage();
                }

                pins.write(rest.get(0), pins.root.resolve(rest.get(1)), rest.get(2));
                System.out.println("Pinned " + rest.get(0) + " to " + rest.get(2));
            }
            case "local" -> pins.local(rest);
            case "release" -> {
                if (rest.size() != 1) {
                    usage();
                }

                System.out.println(pins.release(rest.get(0)));
            }
            default -> usage();
        }
    }

    private static void usage() {
        System.err.println(
                "Usage: java src/dev/ci/AssetPins.java PROJECT-ROOT key [KIND...] | check KIND"
                        + " DIRECTORY | write KIND DIRECTORY TAG | release KIND | local [KIND...]");
        System.exit(2);
    }

    /** A problem with the pins or files of a kind that no build can fix. */
    private static void fail(String message) {
        System.err.println(message);
        System.exit(2);
    }

    List<String> kindNames() {
        List<String> names = new ArrayList<>();

        kinds.keySet().forEach(kind -> names.add((String) kind));

        return names;
    }

    Map<?, ?> definition(String kind) {
        if (!(kinds.get(kind) instanceof Map<?, ?> definition)) {
            fail("Unknown asset kind " + kind + " in " + KINDS);

            return Map.of();
        }

        return definition;
    }

    /** The input key of kind in the working tree. */
    String key(String kind) throws IOException, InterruptedException, NoSuchAlgorithmException {
        Map<?, ?> document = (Map<?, ?>) read(root.resolve(KINDS));
        List<String> pathspecs = new ArrayList<>();

        for (Object list : List.of(document.get("inputs"), definition(kind).get("inputs"))) {
            for (Object pathspec : (List<?>) list) {
                pathspecs.add((String) pathspec);
            }
        }

        Object toolchain = read(root.resolve(TOOLCHAIN));

        for (Object output : (List<?>) document.get("outputs")) {
            withoutPins(section(toolchain, (List<?>) output));
        }

        StringBuilder text = new StringBuilder(kind).append('\n');
        text.append(TOOLCHAIN).append('\t').append(sha256(compact(toolchain))).append('\n');

        for (Map.Entry<String, String> file : blobs(pathspecs).entrySet()) {
            text.append(file.getKey()).append('\t').append(file.getValue()).append('\n');
        }

        return sha256(text.toString());
    }

    /** The files of kind whose pins differ from the built files of directory. */
    List<String> differing(String kind, Path directory)
            throws IOException, NoSuchAlgorithmException {
        Map<String, String> built = built(kind, directory);
        List<String> differing = new ArrayList<>();

        List<Map<String, Object>> pins = pins(read(root.resolve(TOOLCHAIN)), kind);

        for (Map<String, Object> pin : pins) {
            String file = file(pin);

            if (!built.get(file).equals(pin.get("sha256"))) {
                differing.add(file);
            }
        }

        Map<String, Object> descriptor = descriptor(kind, directory, pins);

        if (descriptor != null) {
            Map<String, Object> pinned = new LinkedHashMap<>(pins.get(0));
            pinned.remove("url");

            if (!pinned.equals(descriptor)) {
                differing.add((String) definition(kind).get("descriptor"));
            }
        }

        return differing;
    }

    /**
     * The members of the descriptor file of kind in directory other than url, or null for a kind
     * without one; such a kind has one pin.
     */
    private Map<String, Object> descriptor(
            String kind, Path directory, List<Map<String, Object>> pins) throws IOException {
        if (!(definition(kind).get("descriptor") instanceof String name)) {
            return null;
        }

        Path file = directory.resolve(name);

        if (pins.size() != 1 || !Files.isRegularFile(file)) {
            fail("A descriptor of " + kind + " needs one pin and the built file " + name);
        }

        if (!(read(file) instanceof Map<?, ?> object)) {
            fail("The descriptor " + name + " of " + kind + " is no JSON object");

            return null;
        }

        Map<String, Object> members = new LinkedHashMap<>();
        object.forEach((member, value) -> members.put((String) member, value));
        members.remove("url");

        return members;
    }

    /** The release of voyemu/voyemu-deps that every pin of kind names. */
    String release(String kind) throws IOException {
        List<String> releases = new ArrayList<>();

        for (Map<String, Object> pin : pins(read(root.resolve(TOOLCHAIN)), kind)) {
            String url = (String) pin.get("url");
            String release =
                    url.startsWith(RELEASES)
                            ? url.substring(RELEASES.length(), url.lastIndexOf('/'))
                            : url;

            if (!releases.contains(release)) {
                releases.add(release);
            }
        }

        if (releases.size() != 1 || !releases.get(0).matches(tagged(kind))) {
            fail(
                    "The pins of "
                            + kind
                            + " name "
                            + releases
                            + " instead of one release of "
                            + kind);
        }

        return releases.get(0);
    }

    void write(String kind, Path directory, String tag)
            throws IOException, NoSuchAlgorithmException {
        Path file = root.resolve(TOOLCHAIN);

        Files.writeString(file, repinned(read(file), kind, directory, tag), StandardCharsets.UTF_8);
    }

    /** The pattern of the releases of kind: its name, a hyphen and a lowercase suffix. */
    private static String tagged(String kind) {
        return Pattern.quote(kind) + "-[a-z0-9.-]+";
    }

    private String repinned(Object toolchain, String kind, Path directory, String tag)
            throws IOException, NoSuchAlgorithmException {
        if (!tag.matches(tagged(kind))) {
            fail("Invalid release tag " + tag);
        }

        Map<String, String> built = built(kind, directory);
        List<Map<String, Object>> pins = pins(toolchain, kind);
        Map<String, Object> descriptor = descriptor(kind, directory, pins);

        for (Map<String, Object> pin : pins) {
            String name = file(pin);

            if (descriptor != null) {
                pin.clear();
                pin.put("url", "");
                pin.putAll(descriptor);
            }

            pin.put("url", RELEASES + tag + "/" + name);
            pin.put("sha256", built.get(name));
        }

        return pretty(toolchain);
    }

    void local(List<String> selected) throws Exception {
        Path list = root.resolve(LOCAL);

        if (selected.isEmpty()) {
            Files.deleteIfExists(list);
            System.out.println("Removed " + LOCAL);

            return;
        }

        StringBuilder sums = new StringBuilder();

        for (String kind : selected) {
            Path directory = root.resolve(".local/build/" + kind + "/asset");
            String tag = kind + "-" + key(kind).substring(0, 8);

            if (differing(kind, directory).isEmpty()) {
                System.out.println("The local build of " + kind + " matches its pins");
            } else {
                write(kind, directory, tag);
                System.out.println("Pinned the local build of " + kind + " to " + tag);
            }

            for (Map.Entry<String, String> built : built(kind, directory).entrySet()) {
                String file = root.relativize(directory.resolve(built.getKey())).toString();
                sums.append(built.getValue())
                        .append("  ")
                        .append(file.replace('\\', '/'))
                        .append('\n');
            }
        }

        Files.createDirectories(list.getParent());
        Files.writeString(list, sums.toString(), StandardCharsets.UTF_8);
        System.out.println("Listed the local files in " + LOCAL);
    }

    /** The SHA-256 of each file of directory that a pin of kind may name. */
    private Map<String, String> built(String kind, Path directory)
            throws IOException, NoSuchAlgorithmException {
        Map<String, String> built = new TreeMap<>();
        List<?> extra = definition(kind).get("extra") instanceof List<?> list ? list : List.of();

        if (!Files.isDirectory(directory)) {
            fail("No build of " + kind + " in " + directory);
        }

        try (Stream<Path> files = Files.list(directory)) {
            for (Path file : files.sorted().toList()) {
                String name = file.getFileName().toString();

                if (Files.isRegularFile(file)
                        && !name.equals("SHA256SUMS")
                        && !extra.contains(name)) {
                    built.put(name, sha256(Files.readAllBytes(file)));
                }
            }
        }

        List<String> named = new ArrayList<>();

        for (Map<String, Object> pin : pins(read(root.resolve(TOOLCHAIN)), kind)) {
            String name = file(pin);
            named.add(name);

            if (!built.containsKey(name)) {
                fail("A pin of " + kind + " names " + name + ", which the build did not produce");
            }
        }

        for (String name : built.keySet()) {
            if (!named.contains(name)) {
                fail("Built file " + name + " of " + kind + " has no pin; add a pin that names it");
            }
        }

        return built;
    }

    /** The {url, sha256} pins below the pin sections of kind, a section itself included. */
    List<Map<String, Object>> pins(Object toolchain, String kind) {
        List<Map<String, Object>> pins = new ArrayList<>();

        for (Object path : (List<?>) definition(kind).get("pins")) {
            collect(section(toolchain, (List<?>) path), pins);
        }

        return pins;
    }

    @SuppressWarnings("unchecked")
    private static void collect(Object value, List<Map<String, Object>> pins) {
        if (value instanceof Map<?, ?> map) {
            if (map.get("url") instanceof String) {
                pins.add((Map<String, Object>) map);
            }

            map.values().forEach(member -> collect(member, pins));
        } else if (value instanceof List<?> list) {
            list.forEach(member -> collect(member, pins));
        }
    }

    static String file(Map<String, Object> pin) {
        String url = (String) pin.get("url");

        return url.substring(url.lastIndexOf('/') + 1);
    }

    private static Object section(Object document, List<?> path) {
        Object section = document;

        for (Object member : path) {
            section = section instanceof Map<?, ?> map ? map.get(member) : null;
        }

        return section;
    }

    /** The Git blob ID of each selected file of the working tree, by its path. */
    private Map<String, String> blobs(List<String> pathspecs)
            throws IOException, InterruptedException {
        List<String> command =
                new ArrayList<>(
                        List.of(
                                "git",
                                "-C",
                                root.toString(),
                                "ls-files",
                                "-z",
                                "--cached",
                                "--others",
                                "--exclude-standard",
                                "--deduplicate",
                                "--"));

        command.addAll(pathspecs);
        List<String> paths = new ArrayList<>();

        for (String path : new String(run(command, null), StandardCharsets.UTF_8).split("\0")) {
            // The view of the toolchain pins enters the key in place of the file; a tracked file
            // that the working tree deleted is no input.
            if (!path.isEmpty()
                    && !path.equals(TOOLCHAIN)
                    && Files.isRegularFile(root.resolve(path))) {
                paths.add(path);
            }
        }

        Map<String, String> blobs = new TreeMap<>();

        if (paths.isEmpty()) {
            return blobs;
        }

        String[] ids =
                new String(
                                run(
                                        List.of(
                                                "git",
                                                "-C",
                                                root.toString(),
                                                "hash-object",
                                                "--stdin-paths"),
                                        String.join("\n", paths) + "\n"),
                                StandardCharsets.UTF_8)
                        .split("\n");

        if (ids.length != paths.size()) {
            throw new IOException(
                    "git hash-object returned "
                            + ids.length
                            + " IDs for "
                            + paths.size()
                            + " files");
        }

        for (int i = 0; i < ids.length; i++) {
            blobs.put(paths.get(i), ids[i]);
        }

        return blobs;
    }

    private static byte[] run(List<String> command, String input)
            throws IOException, InterruptedException {
        Process process =
                new ProcessBuilder(command).redirectError(ProcessBuilder.Redirect.INHERIT).start();

        try (OutputStream in = process.getOutputStream()) {
            if (input != null) {
                in.write(input.getBytes(StandardCharsets.UTF_8));
            }
        }

        byte[] output;

        try (InputStream out = process.getInputStream()) {
            output = out.readAllBytes();
        }

        if (process.waitFor() != 0) {
            throw new IOException(String.join(" ", command.subList(0, 4)) + " failed");
        }

        return output;
    }

    /** Removes the url and sha256 members of every object of value. */
    private static void withoutPins(Object value) {
        if (value instanceof Map<?, ?> map) {
            map.remove("url");
            map.remove("sha256");
            map.values().forEach(AssetPins::withoutPins);
        } else if (value instanceof List<?> list) {
            list.forEach(AssetPins::withoutPins);
        }
    }

    private static Map<?, ?> object(Object parent, String member) {
        if (parent instanceof Map<?, ?> map && map.get(member) instanceof Map<?, ?> child) {
            return child;
        }

        throw new IllegalArgumentException(KINDS + " lacks the object " + member);
    }

    static Object read(Path file) throws IOException {
        return new Json(Files.readString(file, StandardCharsets.UTF_8)).parse();
    }

    private static String sha256(String text) throws NoSuchAlgorithmException {
        return sha256(text.getBytes(StandardCharsets.UTF_8));
    }

    private static String sha256(byte[] bytes) throws NoSuchAlgorithmException {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }

    /** JSON in the format of jq -c, the members in document order. */
    static String compact(Object value) {
        StringBuilder out = new StringBuilder();

        write(value, out, -1);

        return out.toString();
    }

    /** JSON in the format of jq --indent 4 with a final newline. */
    static String pretty(Object value) {
        StringBuilder out = new StringBuilder();

        write(value, out, 0);

        return out.append('\n').toString();
    }

    private static void write(Object value, StringBuilder out, int depth) {
        if (value instanceof Map<?, ?> map) {
            container(new ArrayList<>(map.entrySet()), '{', '}', out, depth);
        } else if (value instanceof List<?> list) {
            container(new ArrayList<>(list), '[', ']', out, depth);
        } else if (value instanceof String text) {
            string(text, out);
        } else {
            out.append(((Literal) value).text());
        }
    }

    private static void container(
            List<?> items, char open, char close, StringBuilder out, int depth) {
        out.append(open);

        if (items.isEmpty()) {
            out.append(close);

            return;
        }

        for (int i = 0; i < items.size(); i++) {
            out.append(i == 0 ? "" : ",");

            if (depth >= 0) {
                out.append('\n').append("    ".repeat(depth + 1));
            }

            Object item = items.get(i);

            if (item instanceof Map.Entry<?, ?> entry) {
                string((String) entry.getKey(), out);
                out.append(depth >= 0 ? ": " : ":");
                item = entry.getValue();
            }

            write(item, out, depth >= 0 ? depth + 1 : -1);
        }

        if (depth >= 0) {
            out.append('\n').append("    ".repeat(depth));
        }

        out.append(close);
    }

    private static void string(String text, StringBuilder out) {
        out.append('"');

        for (char c : text.toCharArray()) {
            switch (c) {
                case '"' -> out.append("\\\"");
                case '\\' -> out.append("\\\\");
                case '\b' -> out.append("\\b");
                case '\f' -> out.append("\\f");
                case '\n' -> out.append("\\n");
                case '\r' -> out.append("\\r");
                case '\t' -> out.append("\\t");
                default -> {
                    if (c < 0x20 || c == 0x7f) {
                        out.append(String.format("\\u%04x", (int) c));
                    } else {
                        out.append(c);
                    }
                }
            }
        }

        out.append('"');
    }

    /** A number, true, false or null as written. */
    record Literal(String text) {}

    /** A minimal JSON reader: objects keep their member order, literals keep their text. */
    static final class Json {
        private final String text;
        private int at;

        Json(String text) {
            this.text = text;
        }

        Object parse() {
            Object value = value();

            space();

            if (at != text.length()) {
                throw error("trailing data");
            }

            return value;
        }

        private IllegalArgumentException error(String message) {
            return new IllegalArgumentException("invalid JSON at offset " + at + ": " + message);
        }

        private void space() {
            while (at < text.length() && " \t\r\n".indexOf(text.charAt(at)) >= 0) {
                at++;
            }
        }

        private Object value() {
            space();

            if (at >= text.length()) {
                throw error("unexpected end");
            }

            char c = text.charAt(at);

            if (c == '{') {
                Map<String, Object> map = new LinkedHashMap<>();
                at++;
                space();

                if (peek('}')) {
                    return map;
                }

                do {
                    space();
                    String key = string();
                    space();
                    expect(':');

                    if (map.containsKey(key)) {
                        throw error("duplicate key " + key);
                    }

                    map.put(key, value());
                    space();
                } while (peek(','));

                expect('}');

                return map;
            }

            if (c == '[') {
                List<Object> list = new ArrayList<>();
                at++;
                space();

                if (peek(']')) {
                    return list;
                }

                do {
                    list.add(value());
                    space();
                } while (peek(','));

                expect(']');

                return list;
            }

            if (c == '"') {
                return string();
            }

            int start = at;

            while (at < text.length() && ",]} \t\r\n".indexOf(text.charAt(at)) < 0) {
                at++;
            }

            String literal = text.substring(start, at);

            if (!literal.matches("true|false|null|-?\\d+(\\.\\d+)?([eE][+-]?\\d+)?")) {
                throw error("unexpected " + literal);
            }

            return new Literal(literal);
        }

        private boolean peek(char c) {
            if (at < text.length() && text.charAt(at) == c) {
                at++;

                return true;
            }

            return false;
        }

        private void expect(char c) {
            if (!peek(c)) {
                throw error("expected " + c);
            }
        }

        private String string() {
            expect('"');
            StringBuilder out = new StringBuilder();

            while (at < text.length()) {
                char c = text.charAt(at++);

                if (c == '"') {
                    return out.toString();
                }

                if (c != '\\') {
                    out.append(c);

                    continue;
                }

                if (at >= text.length()) {
                    break;
                }

                char escape = text.charAt(at++);

                switch (escape) {
                    case 'b' -> out.append('\b');
                    case 'f' -> out.append('\f');
                    case 'n' -> out.append('\n');
                    case 'r' -> out.append('\r');
                    case 't' -> out.append('\t');
                    case 'u' -> {
                        if (at + 4 > text.length()) {
                            throw error("short escape");
                        }

                        out.append((char) Integer.parseInt(text.substring(at, at + 4), 16));
                        at += 4;
                    }
                    default -> out.append(escape);
                }
            }

            throw error("unterminated string");
        }
    }
}

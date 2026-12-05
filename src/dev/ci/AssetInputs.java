// Prints the input key of each asset kind that CI builds and publishes.
// Usage: java src/dev/ci/AssetInputs.java PROJECT-ROOT [KIND...]
// Prints "<kind><TAB><key>" for each KIND of src/dev/ci/assets.json, or for every kind. The key is the
// SHA-256 of the kind name, of src/app/toolchain.json without the url and sha256 members of the
// published asset pins that "outputs" names, and of the Git blob ID of every file that the "inputs"
// pathspecs of the file and of the kind select among the tracked and untracked, not ignored files of
// the working tree. So a key changes with every input of the recipe and never with a pin of its
// output, and equal trees give equal keys on every host. Git applies the attributes of each path, so
// a checkout with converted line endings gives the key of the commit.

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

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class AssetInputs {
    static final String KINDS = "src/dev/ci/assets.json";
    static final String TOOLCHAIN = "src/app/toolchain.json";

    private AssetInputs() {}

    public static void main(String[] args)
            throws IOException, InterruptedException, NoSuchAlgorithmException {
        if (args.length < 1) {
            System.err.println("Usage: java src/dev/ci/AssetInputs.java PROJECT-ROOT [KIND...]");
            System.exit(2);
        }

        Path root = Path.of(args[0]).toRealPath();
        Map<?, ?> kinds = object(read(root.resolve(KINDS)), "kinds");
        List<String> selected = new ArrayList<>();

        for (int i = 1; i < args.length; i++) {
            if (!kinds.containsKey(args[i])) {
                System.err.println("Unknown asset kind " + args[i] + " in " + KINDS);
                System.exit(2);
            }

            selected.add(args[i]);
        }

        if (selected.isEmpty()) {
            kinds.keySet().forEach(kind -> selected.add((String) kind));
        }

        for (String kind : selected) {
            System.out.println(kind + "\t" + key(root, kind));
        }
    }

    /** The input key of kind in the working tree of root. */
    static String key(Path root, String kind)
            throws IOException, InterruptedException, NoSuchAlgorithmException {
        Map<?, ?> document = (Map<?, ?>) read(root.resolve(KINDS));
        Map<?, ?> definition = object(object(document, "kinds"), kind);
        List<String> pathspecs = new ArrayList<>();

        for (Object list : List.of(document.get("inputs"), definition.get("inputs"))) {
            for (Object pathspec : (List<?>) list) {
                pathspecs.add((String) pathspec);
            }
        }

        Object toolchain = read(root.resolve(TOOLCHAIN));

        for (Object output : (List<?>) document.get("outputs")) {
            Object section = toolchain;

            for (Object member : (List<?>) output) {
                section = section instanceof Map<?, ?> map ? map.get(member) : null;
            }

            withoutPins(section);
        }

        StringBuilder text = new StringBuilder(kind).append('\n');
        text.append(TOOLCHAIN).append('\t').append(sha256(write(toolchain))).append('\n');

        for (Map.Entry<String, String> file : blobs(root, pathspecs).entrySet()) {
            text.append(file.getKey()).append('\t').append(file.getValue()).append('\n');
        }

        return sha256(text.toString());
    }

    /** The Git blob ID of each selected file of the working tree, by its path. */
    private static Map<String, String> blobs(Path root, List<String> pathspecs)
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
            if (!path.isEmpty() && !path.equals(TOOLCHAIN) && Files.isRegularFile(root.resolve(path))) {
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
            throw new IOException("git hash-object returned " + ids.length + " IDs for " + paths.size() + " files");
        }

        for (int i = 0; i < ids.length; i++) {
            blobs.put(paths.get(i), ids[i]);
        }

        return blobs;
    }

    private static byte[] run(List<String> command, String input)
            throws IOException, InterruptedException {
        Process process = new ProcessBuilder(command).redirectError(ProcessBuilder.Redirect.INHERIT).start();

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
            map.values().forEach(AssetInputs::withoutPins);
        } else if (value instanceof List<?> list) {
            list.forEach(AssetInputs::withoutPins);
        }
    }

    private static Map<?, ?> object(Object parent, String member) {
        if (parent instanceof Map<?, ?> map && map.get(member) instanceof Map<?, ?> child) {
            return child;
        }

        throw new IllegalArgumentException(KINDS + " lacks the object " + member);
    }

    private static Object read(Path file) throws IOException {
        return new Json(Files.readString(file, StandardCharsets.UTF_8)).parse();
    }

    private static String sha256(String text) throws NoSuchAlgorithmException {
        return HexFormat.of()
                .formatHex(
                        MessageDigest.getInstance("SHA-256")
                                .digest(text.getBytes(StandardCharsets.UTF_8)));
    }

    /** Compact JSON with the members in document order and strings escaped one way. */
    static String write(Object value) {
        StringBuilder out = new StringBuilder();
        write(value, out);

        return out.toString();
    }

    private static void write(Object value, StringBuilder out) {
        if (value instanceof Map<?, ?> map) {
            out.append('{');
            String separator = "";

            for (Map.Entry<?, ?> entry : map.entrySet()) {
                out.append(separator);
                string((String) entry.getKey(), out);
                out.append(':');
                write(entry.getValue(), out);
                separator = ",";
            }

            out.append('}');
        } else if (value instanceof List<?> list) {
            out.append('[');
            String separator = "";

            for (Object item : list) {
                out.append(separator);
                write(item, out);
                separator = ",";
            }

            out.append(']');
        } else if (value instanceof String text) {
            string(text, out);
        } else {
            out.append(((Literal) value).text());
        }
    }

    private static void string(String text, StringBuilder out) {
        out.append('"');

        for (char c : text.toCharArray()) {
            if (c == '"' || c == '\\') {
                out.append('\\').append(c);
            } else if (c < 0x20) {
                out.append(String.format("\\u%04x", (int) c));
            } else {
                out.append(c);
            }
        }

        out.append('"');
    }

    /** A number, true, false or null as written. */
    record Literal(String text) {}

    /** A minimal JSON reader: objects keep their member order, literals keep their text. */
    private static final class Json {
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

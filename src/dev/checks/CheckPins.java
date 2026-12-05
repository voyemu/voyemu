// Checks that every external pin names an asset of voyemu/voyemu-deps or an upstream-only prefix.
// Usage: java src/dev/checks/CheckPins.java [project-root]
// A pin is a JSON object with a "url" string in the JSON files of src/ and profiles/ outside tests.
// A pin of a third-party file names its asset in the permanent mirror release mirror-<h>, where h
// is
// the first hexadecimal digit of the asset SHA-256, and has the SHA-256 that src/app/mirror.json
// records for that asset; a pin that may stay upstream starts with a prefix of
// config/config-upstream-pins.txt. The manifest names each asset <sha256>-<file name of its
// upstream URL> and every entry is pinned.

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.regex.Pattern;
import java.util.stream.Stream;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class CheckPins {
    static final String MANIFEST = "src/app/mirror.json";
    static final String UPSTREAM = "config/config-upstream-pins.txt";
    static final String RELEASES = "https://github.com/voyemu/voyemu-deps/releases/download/";
    private static final Pattern SHA256 = Pattern.compile("[0-9a-f]{64}");
    private static final Pattern SPDX = Pattern.compile("[A-Za-z0-9.+-]+");

    private final Path root;
    private final List<String> problems = new ArrayList<>();
    private final Map<String, String> upstream = new LinkedHashMap<>();
    private final Set<String> usedPrefixes = new TreeSet<>();
    private final Map<String, String> mirrored = new TreeMap<>();
    private final Set<String> pinnedNames = new TreeSet<>();
    private int pins;

    private CheckPins(Path root) {
        this.root = root;
    }

    public static void main(String[] args) throws IOException {
        if (args.length > 1) {
            System.err.println("Usage: java src/dev/checks/CheckPins.java [project-root]");
            System.exit(2);
        }

        CheckPins check = new CheckPins(Path.of(args.length == 1 ? args[0] : ".").toRealPath());
        check.run();
        check.problems.forEach(System.out::println);
        System.out.println(
                "Pin check: "
                        + check.pins
                        + " pins, "
                        + check.mirrored.size()
                        + " mirrored files, "
                        + check.problems.size()
                        + " problems");
        System.exit(check.problems.isEmpty() ? 0 : 1);
    }

    /** The asset name of an upstream file: its SHA-256 and the file name of its URL. */
    static String assetName(String url, String sha256) {
        String path = url.split("[?#]", 2)[0];
        String file = path.substring(path.lastIndexOf('/') + 1);

        // GitHub renames other characters of an asset name.
        return sha256 + "-" + file.replaceAll("[^A-Za-z0-9._-]", "_");
    }

    /** The permanent mirror release of an asset: mirror- and the first digit of its SHA-256. */
    static String mirrorRelease(String name) {
        return "mirror-" + name.charAt(0);
    }

    private void run() throws IOException {
        readUpstream();
        readManifest();

        for (String directory : List.of("src", "profiles")) {
            Path start = root.resolve(directory);

            if (!Files.isDirectory(start)) {
                continue;
            }

            try (Stream<Path> walk = Files.walk(start)) {
                for (Path path : walk.filter(Files::isRegularFile).sorted().toList()) {
                    String relative = root.relativize(path).toString().replace('\\', '/');

                    if (relative.endsWith(".json")
                            && !relative.equals(MANIFEST)
                            && !relative.startsWith("src/prepare/test/")
                            && !relative.startsWith("src/dev/checks/test/")
                            && !relative.contains("/testdata/")) {
                        checkFile(path, relative);
                    }
                }
            }
        }

        for (String name : mirrored.keySet()) {
            if (!pinnedNames.contains(name)) {
                problems.add(MANIFEST + ": no pin names the mirrored file " + name);
            }
        }

        for (String prefix : upstream.keySet()) {
            if (!usedPrefixes.contains(prefix)) {
                problems.add(UPSTREAM + ": no pin starts with the upstream prefix " + prefix);
            }
        }
    }

    private void readUpstream() throws IOException {
        Path file = root.resolve(UPSTREAM);

        if (!Files.isRegularFile(file)) {
            return;
        }

        for (String line : Files.readAllLines(file, StandardCharsets.UTF_8)) {
            if (line.isBlank() || line.startsWith("#")) {
                continue;
            }

            String[] parts = line.split(" ", 2);

            if (parts.length < 2
                    || parts[1].isBlank()
                    || !parts[0].startsWith("https://")
                    || parts[0].startsWith(RELEASES)) {
                problems.add(
                        UPSTREAM + ": expected an external HTTPS prefix and a reason: " + line);
            } else {
                upstream.put(parts[0], parts[1]);
            }
        }
    }

    private void readManifest() throws IOException {
        Path file = root.resolve(MANIFEST);

        if (!Files.isRegularFile(file)) {
            return;
        }

        Object document;

        try {
            document = new Json(Files.readString(file, StandardCharsets.UTF_8)).parse();
        } catch (IllegalArgumentException e) {
            problems.add(MANIFEST + ": " + e.getMessage());

            return;
        }

        Map<?, ?> manifest = document instanceof Map<?, ?> map ? map : Map.of();
        Map<?, ?> licenses = manifest.get("licenses") instanceof Map<?, ?> map ? map : Map.of();

        for (Map.Entry<?, ?> license : licenses.entrySet()) {
            checkLicensePin(license.getKey(), license.getValue());
        }

        List<?> files = manifest.get("files") instanceof List<?> list ? list : List.of();
        Set<String> urls = new TreeSet<>();

        for (Object entry : files) {
            checkEntry(entry instanceof Map<?, ?> map ? map : Map.of(), licenses, urls);
        }
    }

    private void checkLicensePin(Object id, Object value) {
        Map<?, ?> pin = value instanceof Map<?, ?> map ? map : Map.of();
        String url = pin.get("url") instanceof String s ? s : "";
        String sha = pin.get("sha256") instanceof String s ? s : "";

        if (!url.startsWith("https://") || !SHA256.matcher(sha).matches()) {
            problems.add(MANIFEST + ": license " + id + " needs url and sha256");
        }
    }

    private static String text(Map<?, ?> map, String key) {
        return map.get(key) instanceof String s ? s : "";
    }

    private void checkEntry(Map<?, ?> pin, Map<?, ?> licenses, Set<String> urls) {
        String name = text(pin, "name"), url = text(pin, "url"), sha = text(pin, "sha256");
        String where = MANIFEST + ": " + (name.isEmpty() ? url : name);

        if (!SHA256.matcher(sha).matches() || !url.startsWith("https://")) {
            problems.add(where + ": needs an HTTPS url and a lowercase sha256");

            return;
        }

        if (!name.equals(assetName(url, sha))) {
            problems.add(where + ": name must be " + assetName(url, sha));
        }

        if (url.startsWith(RELEASES) || upstreamPrefix(url) != null || !urls.add(url)) {
            problems.add(where + ": url must be a distinct upstream URL that may be mirrored");
        }

        checkLicense(where, text(pin, "license"), licenses);
        String previous = mirrored.putIfAbsent(name, sha);

        if (previous != null && !previous.equals(sha)) {
            problems.add(where + ": two SHA-256 values for one name");
        }
    }

    private void checkLicense(String where, String license, Map<?, ?> licenses) {
        if (license.isBlank()) {
            problems.add(where + ": needs a license");
        }

        for (String token : license.split("[\\s()]+", -1)) {
            if (token.isEmpty()
                    || Set.of("AND", "OR", "WITH").contains(token)
                    || token.startsWith("LicenseRef-")) {
                continue;
            }

            if (!SPDX.matcher(token).matches() || !licenses.containsKey(token)) {
                problems.add(where + ": license " + token + " has no text in licenses");
            }
        }
    }

    private String upstreamPrefix(String url) {
        for (String prefix : upstream.keySet()) {
            if (url.startsWith(prefix)) {
                return prefix;
            }
        }

        return null;
    }

    private void checkFile(Path path, String relative) throws IOException {
        Object document;

        try {
            document = new Json(Files.readString(path, StandardCharsets.UTF_8)).parse();
        } catch (IllegalArgumentException e) {
            problems.add(relative + ": " + e.getMessage());

            return;
        }

        walk(document, relative, "");
    }

    private void walk(Object node, String relative, String location) {
        if (node instanceof Map<?, ?> map) {
            if (map.get("url") instanceof String url) {
                checkPin(map, url, relative + " " + (location.isEmpty() ? "." : location));
            }

            for (Map.Entry<?, ?> entry : map.entrySet()) {
                walk(entry.getValue(), relative, location + "." + entry.getKey());
            }
        } else if (node instanceof List<?> list) {
            for (int i = 0; i < list.size(); i++) {
                walk(list.get(i), relative, location + "[" + i + "]");
            }
        }
    }

    private void checkPin(Map<?, ?> pin, String url, String where) {
        pins++;

        if (url.startsWith(RELEASES)) {
            String asset = url.substring(RELEASES.length());
            int slash = asset.indexOf('/');

            if (slash < 0 || !asset.startsWith("mirror-")) {
                return;
            }

            String release = asset.substring(0, slash), name = asset.substring(slash + 1);
            Object sha = pin.containsKey("sha256") ? pin.get("sha256") : pin.get("archive_sha256");

            if (!mirrored.containsKey(name)) {
                problems.add(where + ": " + MANIFEST + " has no file " + name);
            } else if (!release.equals(mirrorRelease(name))) {
                problems.add(
                        where
                                + ": mirror pin names "
                                + release
                                + " instead of "
                                + mirrorRelease(name));
            } else if (!mirrored.get(name).equals(sha)) {
                problems.add(where + ": SHA-256 differs from " + MANIFEST + " for " + name);
            }

            pinnedNames.add(name);

            return;
        }

        String prefix = upstreamPrefix(url);

        if (prefix != null) {
            usedPrefixes.add(prefix);

            return;
        }

        problems.add(where + ": " + url + " is neither mirrored in voyemu-deps nor upstream-only");
    }

    /** A minimal JSON reader: objects keep their key order, numbers stay text. */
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

            return literal;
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

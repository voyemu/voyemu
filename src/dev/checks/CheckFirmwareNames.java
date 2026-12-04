// Checks that code, steps and files are named by mechanism or platform, not by firmware.
// Usage: java src/dev/checks/CheckFirmwareNames.java [project-root]
// The firmware tokens come from the tracked profile directories outside profiles/common*: a with
// the Android major of the name (a9 for free-09-...), the release without dots (603, 6111, 21480,
// rc45), its first two numbers without dots when that gives three or more characters (611) and an
// rc tag with its number (rc1). A name is a run of letters, digits, _ and - with a letter, so
// numeric values such as 603 stay outside the rule; a word is a run of letters and digits in a
// name. A token matches in a word where it starts the word, starts at an upper-case letter after a
// lower-case letter or digit, or, for a number, follows a non-digit, and where no digit or
// lower-case letter follows it. Words starting with 0x and hex runs of 16 or more digits are
// skipped, so CAN ids such as 0x3A9 and hashes pass. Checked are the names of the tracked files of
// src/, .github/ and profiles/ below the profile directory, and the text of the C, C++,
// Objective-C++, Java, shell and CMake code of src/ and the workflows of .github/ outside
// third-party code and tests. config/config-firmware-names.txt lists the files and directories
// that still use firmware names, one "path reason" line each; a directory path ends with /.
// Prints every finding outside the list and every listed path without a finding; exits non-zero
// on any.

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class CheckFirmwareNames {
    private static final String ALLOWLIST = "config/config-firmware-names.txt";
    private static final Pattern NAME = Pattern.compile("[A-Za-z0-9_-]*[A-Za-z][A-Za-z0-9_-]*");
    private static final Pattern WORD = Pattern.compile("[A-Za-z0-9]+");
    private static final Pattern HASH = Pattern.compile("[0-9A-Fa-f]{16,}");
    private static final Pattern RC = Pattern.compile("^(rc[0-9]+)");
    private static final Pattern CODE =
            Pattern.compile(
                    "(?:.*/)?(?:CMakeLists\\.txt|[^/]*\\.(?:c|h|cpp|hpp|mm|inc|java|sh|cmake))");
    private static final Pattern WORKFLOW = Pattern.compile("\\.github/workflows/[^/]*\\.ya?ml");

    private final Path root;
    private final Set<String> tokens = new TreeSet<>();
    private final Map<String, String> allowed = new LinkedHashMap<>();
    private final Map<String, Integer> allowedHits = new LinkedHashMap<>();
    private final List<String> findings = new ArrayList<>();
    private int outside;

    private CheckFirmwareNames(Path root) {
        this.root = root;
    }

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length > 1) {
            System.err.println("Usage: java src/dev/checks/CheckFirmwareNames.java [project-root]");
            System.exit(2);
        }

        CheckFirmwareNames check =
                new CheckFirmwareNames(Path.of(args.length == 1 ? args[0] : ".").toRealPath());
        check.list();
        check.run();
        int stale = 0;

        for (String path : check.allowed.keySet()) {
            if (!check.allowedHits.containsKey(path)) {
                check.findings.add(path + ": listed in " + ALLOWLIST + " without firmware names");
                stale++;
            }
        }

        int hits = check.allowedHits.values().stream().mapToInt(Integer::intValue).sum();
        check.findings.forEach(System.out::println);
        System.out.println(
                "Firmware name check: tokens "
                        + check.tokens
                        + ", "
                        + hits
                        + " listed hits, "
                        + check.outside
                        + " hits outside the list, "
                        + stale
                        + " stale entries");
        System.exit(check.findings.isEmpty() ? 0 : 1);
    }

    private void list() throws IOException {
        Path file = root.resolve(ALLOWLIST);

        if (!Files.isRegularFile(file)) {
            return;
        }

        for (String line : Files.readAllLines(file, StandardCharsets.UTF_8)) {
            String entry = line.strip();

            if (entry.isEmpty() || entry.startsWith("#")) {
                continue;
            }

            int space = entry.indexOf(' ');
            String path = space < 0 ? entry : entry.substring(0, space);
            String reason = space < 0 ? "" : entry.substring(space + 1).strip();

            if (reason.isEmpty()) {
                findings.add(ALLOWLIST + ": entry without a reason: " + path);
            }

            if (allowed.put(path, reason) != null) {
                findings.add(ALLOWLIST + ": duplicate entry: " + path);
            }
        }
    }

    private void run() throws IOException, InterruptedException {
        List<String> files = tracked();

        for (String file : files) {
            String[] parts = file.split("/", 3);

            if (parts.length == 3
                    && parts[0].equals("profiles")
                    && !parts[1].startsWith("common")) {
                addTokens(parts[1]);
            }
        }

        for (String file : files) {
            if (!file.contains("/third_party/")) {
                checkName(file);
                checkText(file);
            }
        }
    }

    private void checkName(String file) {
        String[] parts = file.split("/", 3);
        String name = null;

        if (file.startsWith("src/") || file.startsWith(".github/")) {
            name = file;
        } else if (parts.length == 3 && parts[0].equals("profiles")) {
            name = parts[2];
        }

        if (name != null) {
            for (String found : find(name)) {
                report(file, file + ": firmware token " + found + " in the file name");
            }
        }
    }

    private void checkText(String file) throws IOException {
        Path path = root.resolve(file);

        if (!code(file) || !Files.isRegularFile(path)) {
            return;
        }

        List<String> lines = Files.readAllLines(path, StandardCharsets.UTF_8);

        for (int i = 0; i < lines.size(); i++) {
            for (String found : find(lines.get(i))) {
                report(file, file + ":" + (i + 1) + ": firmware token " + found);
            }
        }
    }

    // Tests use firmware as data; third-party code is not ours; this check names its tokens.
    private static boolean code(String file) {
        String name = file.substring(file.lastIndexOf('/') + 1);

        if (file.startsWith(".github/")) {
            return WORKFLOW.matcher(file).matches();
        }

        return file.startsWith("src/")
                && CODE.matcher(file).matches()
                && !file.startsWith("src/prepare/test/")
                && !file.startsWith("src/dev/checks/test/")
                && !file.equals("src/dev/checks/CheckFirmwareNames.java")
                && !file.startsWith("src/dev/format/test/")
                && !name.contains(".test.")
                && !name.endsWith("Test.java");
    }

    private void addTokens(String profile) {
        String[] segments = profile.split("-", -1);

        if (segments.length < 2) {
            return;
        }

        if (segments[1].matches("[0-9]+")) {
            tokens.add("a" + Integer.parseInt(segments[1]));
        }

        String release = segments[segments.length - 1].toLowerCase(Locale.ROOT);
        String plain = release.replace(".", "");

        if (plain.length() >= 3) {
            tokens.add(plain);
        }

        String[] numbers = release.split("\\.", -1);

        if (numbers.length > 2 && (numbers[0] + numbers[1]).length() >= 3) {
            tokens.add(numbers[0] + numbers[1]);
        }

        Matcher rc = RC.matcher(release);

        if (rc.find()) {
            tokens.add(rc.group(1));
        }
    }

    private List<String> find(String text) {
        List<String> found = new ArrayList<>();
        Matcher names = NAME.matcher(text);

        while (names.find()) {
            words(names.group(), found);
        }

        return found;
    }

    private void words(String name, List<String> found) {
        Matcher words = WORD.matcher(name);

        while (words.find()) {
            String word = words.group();
            String lower = word.toLowerCase(Locale.ROOT);

            if (lower.startsWith("0x") || HASH.matcher(word).matches()) {
                continue;
            }

            for (String token : tokens) {
                for (int at = lower.indexOf(token); at >= 0; at = lower.indexOf(token, at + 1)) {
                    if (starts(word, at, token) && ends(word, at + token.length())) {
                        found.add(token + " in " + word);
                    }
                }
            }
        }
    }

    private static boolean starts(String word, int at, String token) {
        if (at == 0) {
            return true;
        }

        char before = word.charAt(at - 1);

        if (Character.isDigit(token.charAt(0))) {
            return !Character.isDigit(before);
        }

        return Character.isUpperCase(word.charAt(at))
                && (Character.isLowerCase(before) || Character.isDigit(before));
    }

    private static boolean ends(String word, int end) {
        if (end == word.length()) {
            return true;
        }

        char after = word.charAt(end);

        return !Character.isDigit(after) && !Character.isLowerCase(after);
    }

    private void report(String file, String finding) {
        String entry = entry(file);

        if (entry != null) {
            allowedHits.merge(entry, 1, Integer::sum);
        } else {
            outside++;
            findings.add(finding);
        }
    }

    private String entry(String file) {
        if (allowed.containsKey(file)) {
            return file;
        }

        for (String path : allowed.keySet()) {
            if (path.endsWith("/") && file.startsWith(path)) {
                return path;
            }
        }

        return null;
    }

    private List<String> tracked() throws IOException, InterruptedException {
        Process process =
                new ProcessBuilder("git", "-C", root.toString(), "ls-files", "-z")
                        .redirectError(ProcessBuilder.Redirect.INHERIT)
                        .start();
        ByteArrayOutputStream output = new ByteArrayOutputStream();

        try (InputStream input = process.getInputStream()) {
            input.transferTo(output);
        }

        if (process.waitFor() != 0) {
            throw new IOException("git ls-files failed in " + root);
        }

        List<String> files = new ArrayList<>();

        for (String file : output.toString(StandardCharsets.UTF_8).split("\0", -1)) {
            if (!file.isEmpty()) {
                files.add(file);
            }
        }

        files.sort(null);

        return files;
    }
}

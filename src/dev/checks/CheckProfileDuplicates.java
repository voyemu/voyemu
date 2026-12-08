// Checks that a profile keeps no copy of a file that another profile directory holds: shared files
// live once in a profiles/common* directory and profiles reference them. A tracked non-empty file
// in profiles/<profile>/ fails when a tracked file with the same bytes exists in another directory
// of profiles/, common or not; a platform common layer profiles/common-<platform> compares only
// with profiles of that platform, while profiles/common compares with every profile.
// config/config-profile-duplicates.txt lists the files and directories that still hold copies, one
// "path reason" line each; a directory path ends with /.
// Usage: java src/dev/checks/CheckProfileDuplicates.java [project-root]
// Prints every copy outside the list and every listed path without a copy; exits non-zero on any.

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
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
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class CheckProfileDuplicates {
    private static final String ALLOWLIST = "config/config-profile-duplicates.txt";

    private final Path root;
    private final Map<String, String> allowed = new LinkedHashMap<>();
    private final Map<String, Integer> allowedHits = new LinkedHashMap<>();
    private final Map<String, String> platforms = new LinkedHashMap<>();
    private final List<String> findings = new ArrayList<>();
    private int copies;
    private int outside;

    private CheckProfileDuplicates(Path root) {
        this.root = root;
    }

    public static void main(String[] args) throws IOException, InterruptedException {
        if (args.length > 1) {
            System.err.println(
                    "Usage: java src/dev/checks/CheckProfileDuplicates.java [project-root]");
            System.exit(2);
        }

        CheckProfileDuplicates check =
                new CheckProfileDuplicates(Path.of(args.length == 1 ? args[0] : ".").toRealPath());
        check.list();
        check.scan();
        int stale = 0;

        for (String path : check.allowed.keySet()) {
            if (!check.allowedHits.containsKey(path)) {
                check.findings.add(path + ": listed in " + ALLOWLIST + " without a copy");
                stale++;
            }
        }

        check.findings.forEach(System.out::println);
        System.out.println(
                "Profile duplicate check: "
                        + check.copies
                        + " copies, "
                        + check.outside
                        + " outside the list, "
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

    private void scan() throws IOException, InterruptedException {
        Map<String, List<String>> byContent = new TreeMap<>();

        for (String file : tracked()) {
            String[] parts = file.split("/", 3);

            if (parts.length < 3 || !parts[0].equals("profiles")) {
                continue;
            }

            Path path = root.resolve(file);

            if (!Files.isRegularFile(path)) {
                continue;
            }

            byte[] bytes = Files.readAllBytes(path);

            if (bytes.length > 0) {
                byContent.computeIfAbsent(sha256(bytes), key -> new ArrayList<>()).add(file);
            }
        }

        for (List<String> group : byContent.values()) {
            for (String file : group) {
                String directory = directory(file);

                if (directory.startsWith("common")) {
                    continue;
                }

                String other = null;

                for (String candidate : group) {
                    if (directory(candidate).equals(directory) || !comparable(file, candidate)) {
                        continue;
                    }

                    other = candidate;
                    break;
                }

                if (other == null) {
                    continue;
                }

                copies++;
                String entry = entry(file);

                if (entry != null) {
                    allowedHits.merge(entry, 1, Integer::sum);
                } else {
                    outside++;
                    findings.add(file + ": same bytes as " + other);
                }
            }
        }
    }

    private static String directory(String file) {
        return file.split("/", 3)[1];
    }

    /**
     * Whether a file of one directory may hold the same bytes as a file of another: a platform
     * common layer profiles/common-&lt;platform&gt; serves only the profiles of that platform,
     * while profiles/common and every profile pair stay comparable.
     */
    private boolean comparable(String first, String second) throws IOException {
        String other = directory(second);

        if (!other.startsWith("common-")) {
            return true;
        }

        return platformOf(other).equals(platformOf(directory(first)));
    }

    /**
     * The platform a directory serves: profiles/common every one, profiles/common-&lt;x&gt; one.
     */
    private String platformOf(String directory) throws IOException {
        if (directory.equals("common")) {
            return "";
        }

        if (directory.startsWith("common-")) {
            return directory.substring("common-".length()).replace("-", "");
        }

        if (platforms.containsKey(directory)) {
            return platforms.get(directory);
        }

        Path definition = root.resolve("profiles").resolve(directory).resolve("profile.json");
        String platform = "";

        if (Files.isRegularFile(definition)) {
            Matcher match =
                    Pattern.compile("\"platform\"\\s*:\\s*\"([a-z0-9]+)\"")
                            .matcher(Files.readString(definition, StandardCharsets.UTF_8));

            if (match.find()) {
                platform = match.group(1);
            }
        }

        platforms.put(directory, platform);

        return platform;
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
                new ProcessBuilder("git", "-C", root.toString(), "ls-files", "-z", "profiles")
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

    private static String sha256(byte[] bytes) {
        try {
            return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }
}

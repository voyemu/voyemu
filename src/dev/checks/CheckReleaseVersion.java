// Checks that the version of src/app/CMakeLists.txt is the version of the changelogs. The first
// "## " heading of CHANGELOG.md and CHANGELOG.ru.md must be "## VERSION" or "## VERSION — DATE",
// the same in both, with VERSION equal to VOYEMU_VERSION and, when the heading has a date, DATE
// equal to VOYEMU_RELEASE_DATE. A heading without a date describes a release in preparation:
// VOYEMU_RELEASE_DATE stays empty until src/dev/release/version.sh dates the heading, so a
// version in preparation never inherits the date of the released one before it.
// Usage: java src/dev/checks/CheckReleaseVersion.java [project-root]
// Prints every mismatch and a summary; exits non-zero on any of them.

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class CheckReleaseVersion {
    private static final String CMAKE = "src/app/CMakeLists.txt";
    private static final List<String> CHANGELOGS = List.of("CHANGELOG.md", "CHANGELOG.ru.md");
    private static final String VERSION_FORMAT = "\\d+\\.\\d+\\.\\d+(?:-[0-9A-Za-z.]+)?";
    private static final Pattern VERSION = Pattern.compile(VERSION_FORMAT);
    private static final Pattern DATE = Pattern.compile("\\d{4}-\\d{2}-\\d{2}");
    private static final Pattern HEADING =
            Pattern.compile("## (" + VERSION_FORMAT + ")(?: — (\\d{4}-\\d{2}-\\d{2}))?");

    private final Path root;
    private final List<String> findings = new ArrayList<>();

    private CheckReleaseVersion(Path root) {
        this.root = root;
    }

    public static void main(String[] args) throws IOException {
        if (args.length > 1) {
            System.err.println(
                    "Usage: java src/dev/checks/CheckReleaseVersion.java [project-root]");
            System.exit(2);
        }

        CheckReleaseVersion check =
                new CheckReleaseVersion(Path.of(args.length == 1 ? args[0] : ".").toRealPath());
        String cmake = check.read(CMAKE);
        String version = check.cmakeValue(cmake, "VOYEMU_VERSION", VERSION, false);
        String date = check.cmakeValue(cmake, "VOYEMU_RELEASE_DATE", DATE, true);
        String first = null;

        for (String changelog : CHANGELOGS) {
            String heading = check.heading(changelog);

            if (heading == null) {
                continue;
            }

            if (first == null) {
                first = heading;
            } else if (!first.equals(heading)) {
                check.findings.add(
                        changelog
                                + ": first heading \""
                                + heading
                                + "\" differs from \""
                                + first
                                + "\" of "
                                + CHANGELOGS.get(0));
            }

            check.compare(changelog, heading, version, date);
        }

        check.findings.forEach(System.out::println);
        System.out.println(
                "Release version check: "
                        + version
                        + (date == null || date.isEmpty() ? " in preparation" : " of " + date)
                        + ", "
                        + check.findings.size()
                        + " problems");
        System.exit(check.findings.isEmpty() ? 0 : 1);
    }

    private String cmakeValue(String cmake, String name, Pattern format, boolean allowEmpty) {
        Matcher set =
                Pattern.compile("^set\\(" + name + " \"([^\"]*)\"\\)$", Pattern.MULTILINE)
                        .matcher(cmake);

        if (!set.find()) {
            findings.add(CMAKE + ": no set(" + name + " \"...\")");

            return null;
        }

        String value = set.group(1);

        if (allowEmpty && value.isEmpty()) {
            return value;
        }

        if (!format.matcher(value).matches()) {
            findings.add(CMAKE + ": " + name + " \"" + value + "\" is malformed");

            return null;
        }

        return value;
    }

    private String heading(String changelog) throws IOException {
        for (String line : read(changelog).split("\n", -1)) {
            if (line.startsWith("## ")) {
                return line.strip();
            }
        }

        findings.add(changelog + ": no \"## \" heading");

        return null;
    }

    private void compare(String changelog, String heading, String version, String date) {
        Matcher matcher = HEADING.matcher(heading);

        if (!matcher.matches()) {
            findings.add(
                    changelog
                            + ": first heading \""
                            + heading
                            + "\" is not \"## VERSION\" or \"## VERSION — YYYY-MM-DD\"");

            return;
        }

        if (version != null && !matcher.group(1).equals(version)) {
            findings.add(
                    changelog
                            + ": first heading names "
                            + matcher.group(1)
                            + ", "
                            + CMAKE
                            + " sets VOYEMU_VERSION "
                            + version);
        }

        // The dated heading of a release requires its date; an undated heading marks a release in
        // preparation, and its cmake date stays empty instead of inheriting the dated release
        // before it.
        if (date != null && matcher.group(2) != null && !matcher.group(2).equals(date)) {
            findings.add(
                    changelog
                            + ": first heading dates "
                            + matcher.group(2)
                            + ", "
                            + CMAKE
                            + " sets VOYEMU_RELEASE_DATE "
                            + (date.isEmpty() ? "no date" : date));
        }

        if (date != null && !date.isEmpty() && matcher.group(2) == null) {
            findings.add(
                    changelog
                            + ": the first heading names a release in preparation, but "
                            + CMAKE
                            + " still sets VOYEMU_RELEASE_DATE "
                            + date);
        }
    }

    private String read(String name) throws IOException {
        Path file = root.resolve(name);

        if (!Files.isRegularFile(file)) {
            findings.add(name + ": missing");

            return "";
        }

        return Files.readString(file, StandardCharsets.UTF_8).replace("\r\n", "\n");
    }
}

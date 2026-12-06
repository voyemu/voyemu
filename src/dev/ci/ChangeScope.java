// Selects the CI work that a change needs. CHANGES lists the paths that the change adds, modifies
// or
// removes, relative to the project root, one per line; the ci workflow takes them from git diff.
// Usage:
//   java src/dev/ci/ChangeScope.java scope CHANGES
//     Prints prepare=true|false and java=true|false for GITHUB_OUTPUT: whether the change touches
// the
//     inputs of the source-fixture suites or the Java sources and settings of Error Prone.
//   java src/dev/ci/ChangeScope.java tidy CHANGES BUILD DEPS
//     Prints the Ninja targets of the clang-tidy checks that the change needs in the build tree
// BUILD,
//     one per line: tidy-check when the change touches the clang-tidy configuration or the build
//     logic, else tidy/<source>.check for each checked source in BUILD/tidy/files.txt that changed
// or
//     includes a changed file. DEPS is the output of ninja -t deps after the build, which lists
// each
//     object file with its source first and the files that it includes.

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;

// A single-file program started as java <file>.java; the launcher needs no package.
@SuppressWarnings("DefaultPackage")
public final class ChangeScope {
    // Inputs of the source-fixture suites beyond the C++ that the build jobs test on every change.
    private static final List<String> PREPARE_PREFIXES =
            List.of(
                    "src/prepare/",
                    "profiles/",
                    "src/guest/android/",
                    "src/app/prepare/",
                    "src/dev/toolchains/",
                    "src/dev/ci/",
                    ".github/");
    private static final Set<String> PREPARE_FILES =
            Set.of(
                    "src/app/CMakeLists.txt",
                    "src/app/toolchain.json",
                    "src/app/dependencies.lock.json");
    // Error Prone reads every tracked Java source, the source roots of component.json and its pins.
    private static final Set<String> JAVA_FILES =
            Set.of(
                    "src/app/errorprone.cmake",
                    "src/app/source_files.cmake",
                    "src/app/toolchain.json",
                    "src/prepare/toolchain.json",
                    "src/prepare/libraries.json");
    // Files that change how clang-tidy runs or how every source compiles.
    private static final Set<String> TIDY_FILES =
            Set.of("config/config-clang-tidy.yaml", "src/app/CMakeLists.txt");
    private static final String TIDY_ALL = "tidy-check";

    private ChangeScope() {}

    public static void main(String[] args) throws IOException {
        if (args.length == 2 && args[0].equals("scope")) {
            List<String> changes = read(Path.of(args[1]));
            System.out.println("prepare=" + changes.stream().anyMatch(ChangeScope::prepare));
            System.out.println("java=" + changes.stream().anyMatch(ChangeScope::java));
        } else if (args.length == 4 && args[0].equals("tidy")) {
            for (String target : tidy(read(Path.of(args[1])), Path.of(args[2]), Path.of(args[3]))) {
                System.out.println(target);
            }
        } else {
            System.err.println(
                    "Usage: java src/dev/ci/ChangeScope.java scope CHANGES\n"
                            + "       java src/dev/ci/ChangeScope.java tidy CHANGES BUILD DEPS");
            System.exit(2);
        }
    }

    private static boolean prepare(String path) {
        return PREPARE_FILES.contains(path) || PREPARE_PREFIXES.stream().anyMatch(path::startsWith);
    }

    private static boolean java(String path) {
        return path.endsWith(".java")
                || path.endsWith("/component.json")
                || path.startsWith(".github/")
                || JAVA_FILES.contains(path);
    }

    private static boolean tidyAll(String path) {
        return TIDY_FILES.contains(path)
                || path.matches("src/app/[^/]+\\.cmake")
                || path.startsWith("src/dev/toolchains/");
    }

    private static Set<String> tidy(List<String> changes, Path build, Path deps)
            throws IOException {
        if (changes.stream().anyMatch(ChangeScope::tidyAll)) {
            return Set.of(TIDY_ALL);
        }
        Set<String> checked = new LinkedHashSet<>(read(build.resolve("tidy/files.txt")));
        Set<String> changed = new LinkedHashSet<>(changes);
        Set<String> sources = new TreeSet<>();
        for (String path : changes) {
            if (checked.contains(path)) {
                sources.add(path);
            }
        }
        Path root = Path.of("").toAbsolutePath().normalize();
        Path base = build.toAbsolutePath().normalize();
        String source = null;
        boolean selected = false;
        for (String line : Files.readAllLines(deps, StandardCharsets.UTF_8)) {
            if (line.isBlank()) {
                continue;
            }
            if (!Character.isWhitespace(line.charAt(0))) {
                // An object file; its first dependency is its source.
                source = null;
                selected = false;
                continue;
            }
            Path file = base.resolve(line.strip()).normalize();
            String path = file.startsWith(root) ? relative(root, file) : file.toString();
            if (source == null) {
                source = checked.contains(path) ? path : "";
            }
            if (!selected && !source.isEmpty() && changed.contains(path)) {
                sources.add(source);
                selected = true;
            }
        }
        Set<String> targets = new LinkedHashSet<>();
        for (String path : sources) {
            targets.add("tidy/" + path + ".check");
        }
        return targets;
    }

    private static String relative(Path root, Path file) {
        return root.relativize(file).toString().replace('\\', '/');
    }

    private static List<String> read(Path file) throws IOException {
        return Files.readAllLines(file, StandardCharsets.UTF_8).stream()
                .map(String::strip)
                .filter(line -> !line.isEmpty())
                .toList();
    }
}

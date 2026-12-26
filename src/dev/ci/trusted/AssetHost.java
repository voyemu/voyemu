import java.net.NetworkInterface;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

// Identity, versions and separation are prerequisites, never assertions from a build result.
@SuppressWarnings("DefaultPackage")
final class AssetHost extends AssetProtocol {
    static void environment(Map<String, String> env, boolean executor) {
        for (String key : env.keySet()) {
            require(
                    !key.matches(
                            "(?i)(.*TOKEN.*|.*SECRET.*|.*PASSWORD.*|.*PRIVATE_KEY.*|GITHUB_.*|GH_.*|DYLD_.*|LD_.*|JAVA_TOOL_OPTIONS|JDK_JAVA_OPTIONS|_JAVA_OPTIONS|BASH_ENV|ENV|SSH_.*|GIT_.*)"),
                    "Unexpected ambient capabilities");
        }

        if (executor) {
            require(
                    Set.of("HOME", "TMPDIR", "PATH", "JAVA_HOME", "DEVELOPER_DIR", "LC_ALL", "PWD")
                            .containsAll(env.keySet()),
                    "Unexpected executor environment");
        }
    }

    static void match(Object inventory, String host, Map<String, String> actual) {
        var expected = map(field(inventory, "hosts", host));

        require(
                !actual.isEmpty() && expected.equals(actual),
                "Host identity/version drift: " + host);
        require(
                !actual.get("uid").equals("0")
                        && !text(inventory, "hosts", "macos", "uid")
                                .equals(text(inventory, "hosts", "publisher", "uid")),
                "Account separation");
    }

    static Map<String, String> facts(boolean mac, boolean writer) throws Exception {
        var facts = new TreeMap<String, String>();

        facts.put("uid", run(HERE, "/usr/bin/id", "-u"));
        facts.put("system", run(HERE, "/usr/bin/uname", "-srm"));
        facts.put("java", Runtime.version().toString());
        facts.put("git", run(HERE, "git", "--version"));

        if (mac) {
            facts.put("os", run(HERE, "/usr/bin/sw_vers", "-productVersion"));
            facts.put(
                    "clang",
                    run(HERE, "/usr/bin/xcrun", "clang", "--version")
                            .lines()
                            .findFirst()
                            .orElseThrow());
            facts.put("sdk", run(HERE, "/usr/bin/xcrun", "--show-sdk-version"));
            require(
                    run(HERE, "/usr/bin/xcrun", "--find", "clang")
                            .startsWith("/Library/Developer/CommandLineTools/"),
                    "Unapproved CLT");
        } else {
            facts.put(
                    "os",
                    Files.readString(Path.of("/usr/lib/os-release"))
                            .lines()
                            .filter(line -> line.startsWith("PRETTY_NAME="))
                            .findFirst()
                            .orElseThrow());
            facts.put("libc", run(HERE, "getconf", "GNU_LIBC_VERSION"));
            facts.put("make", run(HERE, "make", "--version").lines().findFirst().orElseThrow());
        }

        if (writer) {
            facts.put("gh", run(HERE, "gh", "--version").lines().findFirst().orElseThrow());
        } else {
            facts.put("python", run(HERE, "/usr/bin/python3", "--version"));
        }

        return facts;
    }

    static void publisher(Path state, String inputs, String policy) throws Exception {
        environment(System.getenv(), false);
        require(
                System.getProperty("os.name").equals("Mac OS X")
                        && System.getProperty("os.arch").equals("aarch64"),
                "Publisher platform");
        Path home = Path.of(System.getenv("HOME")).toRealPath();
        require(
                state.equals(home.resolve(".voyemu-assets"))
                        && !state.startsWith(HERE)
                        && !HERE.startsWith(state),
                "Private publisher root");
        Path installed = state.resolve("classes");
        require(
                Path.of(System.getProperty("java.class.path")).equals(installed)
                        && installed.toRealPath().equals(installed),
                "Not installed");
        var hashes = new TreeMap<String, String>();

        for (Path file : files(installed)) {
            regular(file);
            require(
                    file.getParent().equals(installed)
                            && file.getFileName().toString().endsWith(".class"),
                    "Installed classpath");
            hashes.put(name(file.getFileName().toString().replace('$', '-')), digest(file));
        }

        hashes.put("launcher", digest(state.resolve("trusted-assets")));
        require(hash(sums(hashes)).equals(policy), "Unreviewed publisher");
        Path inventory = state.resolve("inventory.json");
        require(digest(inventory).equals(inputs), "Inventory drift");
        match(AssetPins.read(inventory), "publisher", facts(true, true));
    }

    static String encoding() throws Exception {
        return "0x"
                + Integer.toHexString(Integer.parseInt(run(HERE, "/usr/bin/id", "-u")))
                + ":0x0:0x0";
    }

    static void isolated(boolean mac) throws Exception {
        var env = new TreeMap<>(System.getenv());

        if (mac) {
            // CoreFoundation otherwise injects an ambient text encoding into the JVM.
            require(
                    encoding().equals(env.remove("__CF_USER_TEXT_ENCODING")),
                    "Unexpected Mac encoding");
        }

        environment(env, true);

        for (String dir : List.of("home", "tmp")) {
            Path path = HERE.resolve(dir);
            Path actual = Path.of(System.getenv(dir.equals("home") ? "HOME" : "TMPDIR"));

            if (mac && dir.equals("tmp")) {
                // The macOS JVM can restore Darwin's per-user TMPDIR on startup. It must
                // be inaccessible. Both JVM I/O and every child use the private directory.
                require(
                        path.equals(Path.of(System.getProperty("java.io.tmpdir")))
                                && (path.equals(actual)
                                        || (actual.startsWith("/var/folders")
                                                && !Files.isReadable(actual)
                                                && !Files.isWritable(actual))),
                        "Shared Mac tmp");
                actual = Path.of(run(HERE, "/usr/bin/printenv", "TMPDIR"));
            }

            require(path.toRealPath().equals(path) && path.equals(actual), "Shared HOME/TMP");
        }

        require(
                !Files.isReadable(HERE.resolve("home/.ssh"))
                        && !Files.isReadable(HERE.resolve("home/.config/gh")),
                "Ambient credentials");
        AssetWorker.binding(AssetWorker.INPUTS);
        AssetWorker.binding(Path.of(System.getProperty("java.class.path")));

        if (mac) {
            require(
                    !Files.isReadable(HERE.getParent()) && !Files.isReadable(Path.of("/Users")),
                    "Mac filesystem isolation");

            try (var socket = new java.net.ServerSocket()) {
                socket.bind(
                        new java.net.InetSocketAddress(
                                java.net.InetAddress.getLoopbackAddress(), 0));
                throw new IllegalStateException("Network not isolated");
            } catch (java.net.SocketException denied) {
                require(
                        denied.getMessage().contains("permitted")
                                || denied.getMessage().contains("denied"),
                        "Network denial not proven");
            }
        } else {
            require(
                    HERE.equals(Path.of("/work"))
                            && !Files.exists(Path.of("/home"))
                            && !Files.exists(Path.of("/root"))
                            && !Files.exists(Path.of("/run"))
                            && NetworkInterface.networkInterfaces()
                                    .allMatch(n -> n.getName().equals("lo")),
                    "Linux namespace isolation");
            require(
                    Files.readString(Path.of("/proc/self/status"))
                            .lines()
                            .anyMatch(line -> line.matches("CapEff:\\s+0+")),
                    "Worker has capabilities");
        }
    }

    static void provenance(Object policy, String kind, Object facts) {
        if (kind.equals(WINDOWS)) {
            windows(policy, text(facts, "runner"));
            require(field(facts, "tools").equals(List.of()), "Windows tool set");

            return;
        }

        boolean mac = kind.equals(MAC);
        var host = field(policy, "hosts", mac ? "macos" : "linux");
        require(
                text(host, "system").equals(text(facts, "runner"))
                        && List.of(text(host, "python"), text(host, mac ? "clang" : "make"))
                                .equals(field(facts, "tools")),
                "Unapproved host tools");
    }

    static void windows(Object policy, String facts) {
        require(
                facts.matches(
                                "win22 [0-9.]+ Windows X64 github-hosted 25\\.0\\.5\\+8(-LTS)?"
                                        + " 3\\.31\\.10 1\\.13\\.1 0\\.15\\.2")
                        && text(policy, "hosts", "windows", "facts").equals(facts),
                "Windows host drift");
    }
}

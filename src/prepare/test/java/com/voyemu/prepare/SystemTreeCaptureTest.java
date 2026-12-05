package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermissions;
import java.security.MessageDigest;
import java.util.HexFormat;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Proves the live capture of the system partition yields the canonical manifest that the native
 * ext4 reader yields for the same tree in the update archive image (both compare to one shared
 * fixture text), and that the capture is safe on a real vehicle: it enumerates on the device (no
 * path through a host command line), verifies that root, Permissive and the bind engaged, and
 * restores the recorded baseline on every exit path. A stateful fake adb stands in for the vehicle;
 * no device is contacted.
 */
public final class SystemTreeCaptureTest {
    static void check(boolean value, String reason) {
        if (!value) {
            throw new AssertionError(reason);
        }
    }

    interface Probe {
        void run() throws Exception;
    }

    static void rejected(Probe probe) throws Exception {
        boolean failed = false;

        try {
            probe.run();
        } catch (Failure error) {
            failed = true;
        }

        check(failed, "unsafe capture input accepted");
    }

    /**
     * One entry of the fixture partition: kind letter, partition path, octal perms, uid, gid,
     * link-or-null, content-or-null, label and the hex bytes of its capability or null.
     */
    record Fixture(
            String letter,
            String path,
            int perms,
            int uid,
            int gid,
            String link,
            String content,
            String label,
            String capability) {}

    /**
     * The tree of the ext4 fixture of ext4_image.test.cpp: a system-as-root partition with a fast
     * symlink, a file owned above uid 65535, an empty file and logd with its revision 2 capability.
     */
    static List<Fixture> fixture() {
        String rootfs = "u:object_r:rootfs:s0";
        String system = "u:object_r:system_file:s0";

        return List.of(
                new Fixture("d", "/", 0755, 0, 0, null, null, rootfs, null),
                new Fixture("l", "/bin", 0644, 0, 0, "/system/bin", null, rootfs, null),
                new Fixture(
                        "f",
                        "/init",
                        0750,
                        0,
                        2000,
                        null,
                        "init\n",
                        "u:object_r:init_exec:s0",
                        null),
                new Fixture("d", "/system", 0755, 0, 0, null, null, system, null),
                new Fixture("f", "/system/big", 0644, 100000, 0, null, "", system, null),
                new Fixture(
                        "f",
                        "/system/logd",
                        0550,
                        1036,
                        1036,
                        null,
                        "logd",
                        "u:object_r:logd_exec:s0",
                        "0100000240000040000000000400000000000000"));
    }

    static int stModeBits(String letter) {
        return switch (letter) {
            case "d" -> 0x4000;
            case "f" -> 0x8000;
            case "l" -> 0xA000;
            default -> 0;
        };
    }

    static String sha(String content) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");

        return HexFormat.of().formatHex(digest.digest(content.getBytes(StandardCharsets.UTF_8)));
    }

    /** The device path of a partition path under the bind of the capture. */
    static String device(String path) {
        return path.equals("/") ? SystemTreeCapture.MOUNT : SystemTreeCapture.MOUNT + path;
    }

    /** The state directory of a fake adb: root-adbd, SELinux and bind directory markers. */
    static Path stateDir(Path adb) {
        return Path.of(adb.toString() + ".state");
    }

    /**
     * A stateful fake adb that stands in for a vehicle starting Enforcing and not rooted. It serves
     * the device-side enumeration of the bound partition, tracks root, Permissive and the bind
     * directory across commands, and refuses an over-long command line the way a real adb/device
     * would. rootGrants=false models a build where `adb root` does not grant root; failPullPath
     * makes one pull fail mid-capture; unbindFails models a bind that cannot be released.
     */
    static Path fakeAdb(Path dir, List<Fixture> entries, boolean rootGrants, String failPullPath)
            throws Exception {
        return fakeAdb(dir, entries, rootGrants, failPullPath, false);
    }

    static Path fakeAdb(
            Path dir,
            List<Fixture> entries,
            boolean rootGrants,
            String failPullPath,
            boolean unbindFails)
            throws Exception {
        StringBuilder stat = new StringBuilder();
        StringBuilder labels = new StringBuilder();
        StringBuilder capabilities = new StringBuilder();
        StringBuilder linkPaths = new StringBuilder();
        StringBuilder linkTargets = new StringBuilder();
        StringBuilder pulls = new StringBuilder();

        for (Fixture entry : entries) {
            String path = device(entry.path());
            int stMode = stModeBits(entry.letter()) | entry.perms();
            long size = entry.letter().equals("f") ? entry.content().length() : 4096;
            // The production format is %f|%u|%g|%s|%n: the raw path is the final field.
            stat.append(Integer.toHexString(stMode))
                    .append("|")
                    .append(entry.uid())
                    .append("|")
                    .append(entry.gid())
                    .append("|")
                    .append(size)
                    .append("|")
                    .append(path)
                    .append("\n");
            labels.append(entry.label()).append(" ").append(path).append("\n");

            if (entry.capability() != null) {
                capabilities.append(entry.capability()).append(" ").append(path).append("\n");
            }

            if (entry.letter().equals("l")) {
                linkPaths.append(path).append("\n");
                linkTargets.append(entry.link()).append("\n");
            }

            if (entry.letter().equals("f")) {
                pulls.append("      ")
                        .append(path)
                        .append(") printf '%s' '")
                        .append(entry.content())
                        .append("' > \"$5\";;\n");
            }
        }

        Path adb = Files.createTempFile(dir, "adb-", "");
        Path state = stateDir(adb);
        Files.createDirectories(state);
        Files.writeString(state.resolve("enforce"), "Enforcing");
        String rootLine =
                rootGrants
                        ? ": > \"$S/root\"; printf 'restarting adbd as root\\n'"
                        : "printf 'adbd cannot run as root in production builds\\n'";
        String pullGuard =
                failPullPath == null
                        ? ""
                        : "  if [ \"$4\" = '" + device(failPullPath) + "' ]; then exit 1; fi\n";
        String script =
                "#!/bin/sh\n"
                        + "S='"
                        + state
                        + "'\n"
                        // ARG_MAX guard: refuse an over-long command line, as adb/the device would.
                        + "all=\"$*\"\n"
                        + "if [ ${#all} -gt 1500 ]; then echo 'argument list too long' >&2;"
                        + " exit 1; fi\n"
                        + "case \"$3\" in\n"
                        + "get-state) printf 'device\\n';;\n"
                        + "root) "
                        + rootLine
                        + ";;\n"
                        + "unroot) rm -f \"$S/root\";;\n"
                        + "wait-for-device) : ;;\n"
                        + "pull)\n"
                        + pullGuard
                        + "  if [ ! -e \"$S/bound\" ]; then exit 1; fi\n"
                        + "  case \"$4\" in\n"
                        + pulls
                        + "    *) exit 1;;\n  esac;;\n"
                        + "shell)\n  case \"$4\" in\n"
                        + "    'id -u') if [ -e \"$S/root\" ]; then printf '0\\n';"
                        + " else printf '2000\\n'; fi;;\n"
                        + "    'getenforce') cat \"$S/enforce\"; printf '\\n';;\n"
                        + "    'setenforce 0') if [ -e \"$S/root\" ]; then"
                        + " printf 'Permissive' > \"$S/enforce\"; fi;;\n"
                        + "    'setenforce 1') if [ -e \"$S/root\" ]; then"
                        + " printf 'Enforcing' > \"$S/enforce\"; fi;;\n"
                        + "    'mkdir "
                        + SystemTreeCapture.MOUNT
                        + "') if [ -e \"$S/directory\" ] || [ ! -e \"$S/root\" ]; then exit 1; fi;"
                        + " : > \"$S/directory\";;\n"
                        + "    'mount -o bind / '*) if [ -e \"$S/directory\" ]; then"
                        + " : > \"$S/bound\"; printf 'bound\\n'; fi;;\n"
                        + (unbindFails
                                ? "    'umount '*) : ;;\n"
                                : "    'umount '*) rm -f \"$S/bound\" \"$S/directory\";"
                                        + " printf 'released\\n';;\n")
                        + "    *getfattr*) cat <<'CP'\n"
                        + capabilities
                        + "CP\n;;\n"
                        + "    *readlink*) cat <<'LT'\n"
                        + linkTargets
                        + "LT\n;;\n"
                        + "    *'-type l'*) cat <<'LP'\n"
                        + linkPaths
                        + "LP\n;;\n"
                        + "    *'ls -dZ'*) cat <<'LB'\n"
                        + labels
                        + "LB\n;;\n"
                        + "    *'stat -c'*) cat <<'ST'\n"
                        + stat
                        + "ST\n;;\n"
                        + "    *) exit 1;;\n  esac;;\n"
                        + "*) exit 1;;\nesac\n";
        Files.writeString(adb, script);
        Files.setPosixFilePermissions(adb, PosixFilePermissions.fromString("rwx------"));

        return adb;
    }

    /** True when the fake vehicle is back at its baseline: Enforcing, not rooted, no bind. */
    static boolean restored(Path state) throws Exception {
        return Files.readString(state.resolve("enforce")).strip().equals("Enforcing")
                && !Files.exists(state.resolve("root"))
                && !Files.exists(state.resolve("bound"))
                && !Files.exists(state.resolve("directory"));
    }

    static void parserUnit() throws Exception {
        String mount = SystemTreeCapture.MOUNT;
        // Metadata pass %f|%u|%g|%s|%n with the raw path last: the root, a file and a symlink.
        var meta =
                SystemTreeCapture.parseMetadata(
                        "41ed|0|0|4096|"
                                + mount
                                + "\n81ed|0|0|32|"
                                + mount
                                + "/system/bin/app_process64\n"
                                + "a1ff|0|0|13|"
                                + mount
                                + "/system/bin/app_process\n");

        check(meta.get("/").kind() == SystemTreeCapture.Kind.DIRECTORY, "root st_mode");
        check(meta.get("/").perms() == 0755, "root perms from st_mode");
        check(
                meta.get("/system/bin/app_process64").kind() == SystemTreeCapture.Kind.FILE
                        && meta.get("/system/bin/app_process64").perms() == 0755,
                "file st_mode and perms");
        check(
                meta.get("/system/bin/app_process").kind() == SystemTreeCapture.Kind.SYMLINK,
                "symlink st_mode");

        // A path that itself contains the delimiter stays whole in the final field.
        var piped =
                SystemTreeCapture.parseMetadata(
                        "41ed|0|0|4096|" + mount + "\n81a4|0|0|3|" + mount + "/etc/a|b\n");
        check(piped.containsKey("/etc/a|b"), "delimiter in path kept in final field");

        var links =
                SystemTreeCapture.parseLinks(
                        mount + "/system/bin/app_process\n" + mount + "/bin\n",
                        "app_process64\n/system/bin\n");
        check(
                links.get("/system/bin/app_process").equals("app_process64")
                        && links.get("/bin").equals("/system/bin"),
                "symlink targets zipped by order");

        var labels =
                SystemTreeCapture.parseLabels(
                        "u:object_r:rootfs:s0 "
                                + mount
                                + "\nu:object_r:zygote_exec:s0 "
                                + mount
                                + "/system/bin/app_process64\n"
                                + "? "
                                + mount
                                + "/system/etc/missing\n");
        check(
                labels.get("/").equals("u:object_r:rootfs:s0")
                        && labels.get("/system/etc/missing").isEmpty(),
                "label parse and missing context");

        var capabilities =
                SystemTreeCapture.parseCapabilities(
                        "01000002c0000000000000000000000000000000 "
                                + mount
                                + "/system/bin/run-as\n");
        check(
                capabilities
                        .get("/system/bin/run-as")
                        .equals(
                                "permitted=00000000000000c0,inheritable=0000000000000000,effective=1"),
                "capability normalization");
        check(
                SystemTreeCapture.capability(
                                "01000003c0000000000000000000000000000000" + "00000000")
                        .equals(capabilities.get("/system/bin/run-as")),
                "revision 3 with root id 0 normalizes like revision 2");

        // Fail closed: a malformed stat line, a path outside the bind, traversal, a tree without
        // its root, a mismatched symlink zip, a label outside the bind and an unknown or rooted
        // capability are all rejected rather than skipped.
        rejected(() -> SystemTreeCapture.parseMetadata("81a4|0|0|" + mount + "/x\n"));
        rejected(() -> SystemTreeCapture.parseMetadata("81a4|0|0|1|/data/x\n"));
        rejected(() -> SystemTreeCapture.parseMetadata("81a4|0|0|1|" + mount + "/x\n"));
        rejected(() -> SystemTreeCapture.partitionPath(mount + "/system/../data/secret"));
        rejected(() -> SystemTreeCapture.partitionPath(mount + "x/init"));
        rejected(() -> SystemTreeCapture.parseLinks(mount + "/a\n" + mount + "/b\n", "t\n"));
        rejected(() -> SystemTreeCapture.parseLabels("u:object_r:x:s0 /vendor/lib\n"));
        rejected(() -> SystemTreeCapture.capability("05000000" + "0".repeat(32)));
        rejected(() -> SystemTreeCapture.capability("01000003" + "0".repeat(32) + "01000000"));
        // A revision 3 value without its root id is a capture failure, not an index error.
        rejected(() -> SystemTreeCapture.capability("01000003" + "0".repeat(32)));
    }

    /**
     * Runs the device command of the capability pass in a local shell on a tree under dir, with
     * getfattr replaced by the given script body or missing when body is null, and returns the
     * parsed capabilities.
     */
    static Map<String, String> capabilityPass(Path dir, String name, String body) throws Exception {
        Path work = dir.resolve(name);
        Path tree = work.resolve("tree");
        Path bin = work.resolve("bin");

        Files.createDirectories(tree.resolve("system"));
        Files.createDirectories(bin);
        Files.writeString(tree.resolve("init"), "init\n");
        Files.writeString(tree.resolve("system/logd"), "logd");

        // The pass needs find, od, tr and sh from the host; getfattr is the only fake.
        for (String tool : List.of("find", "od", "tr", "sh")) {
            for (String directory : List.of("/usr/bin", "/bin")) {
                Path found = Path.of(directory, tool);

                if (Files.isExecutable(found) && !Files.exists(bin.resolve(tool))) {
                    Files.createSymbolicLink(bin.resolve(tool), found);
                }
            }
        }

        if (body != null) {
            Path getfattr = bin.resolve("getfattr");
            Files.writeString(getfattr, "#!/bin/sh\n" + body);
            Files.setPosixFilePermissions(getfattr, PosixFilePermissions.fromString("rwx------"));
        }

        String command =
                SystemTreeCapture.FIND_CAPABILITIES.replace(
                        SystemTreeCapture.MOUNT, tree.toString());
        ProcessBuilder builder = new ProcessBuilder("/bin/sh", "-c", command);
        builder.environment().put("PATH", bin.toString());
        builder.redirectErrorStream(false);
        builder.redirectError(ProcessBuilder.Redirect.DISCARD);
        Process process = builder.start();
        String stdout = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        check(process.waitFor() == 0, "capability pass exited with an error");

        return SystemTreeCapture.parseCapabilities(
                stdout.replace(tree.toString(), SystemTreeCapture.MOUNT));
    }

    /**
     * The capability pass reports a capability, passes over a file without one and fails closed
     * when getfattr is missing, rejects an option or cannot read the attribute.
     */
    static void capabilityPasses(Path dir) throws Exception {
        String logd =
                "\\001\\000\\000\\002\\100\\000\\000\\100\\000\\000\\000\\000\\004\\000\\000\\000"
                        + "\\000\\000\\000\\000";
        String value = "case \"$5\" in */system/logd) printf '" + logd + "';; *) ";
        var toybox =
                capabilityPass(
                        dir,
                        "toybox",
                        value
                                + "echo 'getfattr: getxattr failed: No data available' >&2; exit"
                                + " 1;; esac\n");

        check(
                toybox.equals(
                        Map.of(
                                "/system/logd",
                                "permitted=0000000440000040,inheritable=0000000000000000,"
                                        + "effective=1")),
                "capability pass with ENODATA errors");
        check(
                capabilityPass(dir, "silent", value + "exit 0;; esac\n").size() == 1,
                "capability pass with a silent missing attribute");
        rejected(() -> capabilityPass(dir, "missing", null));
        rejected(() ->
                capabilityPass(
                        dir,
                        "option",
                        "echo 'getfattr: Unknown option only-values' >&2; exit 1\n"));
        rejected(() ->
                capabilityPass(
                        dir,
                        "denied",
                        value
                                + "echo 'getfattr: getxattr failed: Permission denied' >&2; exit"
                                + " 1;; esac\n"));
    }

    public static void main(String[] args) throws Exception {
        parserUnit();

        if (System.getProperty("os.name").toLowerCase(Locale.ROOT).contains("windows")) {
            System.out.println(
                    "System-tree parser units passed; POSIX fake-adb skipped on Windows");

            return;
        }

        String expected =
                Files.readString(
                        Path.of(args[0], "src/prepare/test/fixtures/system-base/manifest.tsv"));
        List<Fixture> entries = fixture();
        Path root =
                Files.createTempDirectory(
                                Path.of(System.getProperty("java.io.tmpdir")),
                                "voyemu-system-tree-")
                        .toRealPath();

        try {
            capabilityPasses(root);

            // Equivalence and safe state handling on a vehicle starting Enforcing and not rooted.
            Path adb = fakeAdb(root, entries, true, null);
            Path state = stateDir(adb);
            Path stage = root.resolve("stage");
            var live = SystemTreeCapture.capture(adb, "fixture-car", root, stage, 64L << 20);

            // The native ext4 reader of ext4_image.test.cpp writes the same text for this tree.
            check(
                    SystemTreeCapture.canonical(live).equals(expected),
                    "live partition capture differs from the ext4 manifest of the same tree");
            // The baseline is restored after a successful capture: Enforcing, not rooted, no bind.
            check(restored(state), "vehicle state not restored after a successful capture");

            var receipt = SystemTreeCapture.receipt(live);
            var counts = Json.obj(receipt, "counts");
            check(
                    Json.integer(counts, "files") == 3
                            && Json.integer(counts, "symlinks") == 1
                            && Json.integer(counts, "directories") == 2
                            && Json.integer(counts, "other") == 0,
                    "receipt counts differ from the fixture");

            // Deterministic across runs.
            var again =
                    SystemTreeCapture.capture(
                            adb, "fixture-car", root, root.resolve("two"), 1 << 26);
            check(
                    SystemTreeCapture.canonical(again).equals(SystemTreeCapture.canonical(live)),
                    "capture is not deterministic across runs");

            // An emulator serial is rejected: the capture is for a physical vehicle.
            rejected(() ->
                    SystemTreeCapture.capture(
                            adb, "emulator-5554", root, root.resolve("e"), 1 << 20));

            // A pull that fails mid-capture still restores the baseline before the error surfaces.
            Path failingAdb = fakeAdb(root, entries, true, "/system/logd");
            rejected(() ->
                    SystemTreeCapture.capture(
                            failingAdb, "fixture-car", root, root.resolve("f"), 64L << 20));
            check(
                    restored(stateDir(failingAdb)),
                    "vehicle state not restored after a mid-capture failure");

            // If root does not engage, the capture fails rather than read an incomplete tree, and
            // leaves the vehicle Enforcing and not rooted.
            Path noRootAdb = fakeAdb(root, entries, false, null);
            rejected(() ->
                    SystemTreeCapture.capture(
                            noRootAdb, "fixture-car", root, root.resolve("n"), 64L << 20));
            check(restored(stateDir(noRootAdb)), "vehicle left changed after a failed root");

            // A bind that cannot be released still fails the capture, and the vehicle still returns
            // to Enforcing and an unrooted adbd.
            Path busyAdb = fakeAdb(root, entries, true, null, true);
            Path busy = stateDir(busyAdb);
            rejected(() ->
                    SystemTreeCapture.capture(
                            busyAdb, "fixture-car", root, root.resolve("b"), 64L << 20));
            check(
                    Files.readString(busy.resolve("enforce")).strip().equals("Enforcing")
                            && !Files.exists(busy.resolve("root")),
                    "vehicle left Permissive or rooted after an unreleased bind");

            // A bind directory left by someone else is neither used nor removed.
            Path leftoverAdb = fakeAdb(root, entries, true, null);
            Path leftover = stateDir(leftoverAdb).resolve("directory");
            Files.writeString(leftover, "");
            rejected(() ->
                    SystemTreeCapture.capture(
                            leftoverAdb, "fixture-car", root, root.resolve("l"), 64L << 20));
            check(Files.exists(leftover), "a foreign bind directory was removed");

            System.out.println(
                    "System partition capture equals the ext4 manifest of the same tree;"
                            + " device-side enumeration, verified root/Permissive/bind and baseline"
                            + " restore (success, mid-capture failure, no-root, unreleased bind and"
                            + " foreign bind directory) proven; no device contacted");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }
}

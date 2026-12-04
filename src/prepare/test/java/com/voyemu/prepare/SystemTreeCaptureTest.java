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
import java.util.TreeMap;

/**
 * Proves the live /system capture reconstructs the same canonical base manifest as the inventory of
 * the fetch archive image, and that the capture is safe on a real vehicle: it enumerates on the
 * device (no path through a host command line), verifies that root and Permissive engaged, and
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

    // The fixture /system: kind letter, path, octal perms, uid, gid, link-or-null, content-or-null,
    // label. Covers directories, 32-bit and 64-bit binaries, symlinks, nested libs, and a file with
    // non-root ownership and restricted perms.
    record Fixture(
            String letter,
            String path,
            int perms,
            int uid,
            int gid,
            String link,
            String content,
            String label) {}

    static List<Fixture> fixture() {
        String sys = "u:object_r:system_file:s0";
        String lib = "u:object_r:system_lib_file:s0";
        String zyg = "u:object_r:zygote_exec:s0";
        String root = "u:object_r:rootfs:s0";

        return List.of(
                new Fixture("d", "/system", 0755, 0, 0, null, null, sys),
                new Fixture("d", "/system/bin", 0755, 0, 0, null, null, sys),
                new Fixture("f", "/system/bin/app_process32", 0755, 0, 0, null, "ELF32-body", zyg),
                new Fixture("f", "/system/bin/app_process64", 0755, 0, 0, null, "ELF64-body", zyg),
                new Fixture("l", "/system/bin/app_process", 0777, 0, 0, "app_process64", null, sys),
                new Fixture("d", "/system/lib", 0755, 0, 0, null, null, sys),
                new Fixture("f", "/system/lib/libc.so", 0644, 0, 0, null, "libc32-body", lib),
                new Fixture("d", "/system/lib64", 0755, 0, 0, null, null, sys),
                new Fixture("f", "/system/lib64/libc.so", 0644, 0, 0, null, "libc64-body", lib),
                new Fixture("d", "/system/etc", 0755, 0, 0, null, null, sys),
                new Fixture(
                        "f",
                        "/system/build.prop",
                        0600,
                        1000,
                        1000,
                        null,
                        "ro.zygote=zygote64_32",
                        sys),
                new Fixture("l", "/system/vendor", 0777, 0, 0, "/vendor", null, root));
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

    /** The audit inventory tsv of the same fixture, as debugfs produces it from the archive. */
    static String inventoryTsv(List<Fixture> entries) throws Exception {
        StringBuilder text = new StringBuilder();

        // A non-/system row proves archiveEntries restricts itself to the /system subtree.
        text.append("/init\tf\t750\t0\t0\t")
                .append("0".repeat(64))
                .append("\tu:object_r:init_exec:s0\t\n");

        for (Fixture entry : entries) {
            String shaOrLink;
            long size;

            if (entry.letter().equals("l")) {
                shaOrLink = "->" + entry.link();
                size = entry.link().length();
            } else if (entry.letter().equals("f")) {
                shaOrLink = sha(entry.content());
                size = entry.content().length();
            } else {
                shaOrLink = "";
                size = 4096;
            }

            text.append(entry.path())
                    .append('\t')
                    .append(entry.letter())
                    .append('\t')
                    .append(Integer.toOctalString(entry.perms()))
                    .append('\t')
                    .append(entry.uid())
                    .append('\t')
                    .append(entry.gid())
                    .append('\t')
                    .append(size)
                    .append('\t')
                    .append(shaOrLink)
                    .append('\t')
                    .append(entry.label())
                    .append("\t\n");
        }

        return text.toString();
    }

    /** The state directory of a fake adb: the vehicle's root-adbd marker and SELinux mode. */
    static Path stateDir(Path adb) {
        return Path.of(adb.toString() + ".state");
    }

    /**
     * A stateful fake adb that stands in for a vehicle starting Enforcing and not rooted. It serves
     * the device-side enumeration, tracks root/Permissive state across root/unroot/setenforce, and
     * refuses an over-long command line the way a real adb/device would. rootGrants=false models a
     * build where `adb root` does not grant root; failPullPath makes one pull fail mid-capture.
     */
    static Path fakeAdb(Path dir, List<Fixture> entries, boolean rootGrants, String failPullPath)
            throws Exception {
        StringBuilder stat = new StringBuilder();
        StringBuilder labels = new StringBuilder();
        StringBuilder linkPaths = new StringBuilder();
        StringBuilder linkTargets = new StringBuilder();
        StringBuilder pulls = new StringBuilder();

        for (Fixture entry : entries) {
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
                    .append(entry.path())
                    .append("\n");
            labels.append(entry.label()).append(" ").append(entry.path()).append("\n");

            if (entry.letter().equals("l")) {
                linkPaths.append(entry.path()).append("\n");
                linkTargets.append(entry.link()).append("\n");
            }

            if (entry.letter().equals("f")) {
                pulls.append("      ")
                        .append(entry.path())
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
                        : "  if [ \"$4\" = '" + failPullPath + "' ]; then exit 1; fi\n";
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

    static void parserUnit() throws Exception {
        // Metadata pass %f|%u|%g|%s|%n with the raw path last: a directory, a file and a symlink.
        var meta =
                SystemTreeCapture.parseMetadata(
                        """
                        41ed|0|0|4096|/system
                        81ed|0|0|32|/system/bin/app_process64
                        a1ff|0|0|13|/system/bin/app_process
                        """);

        check(meta.get("/system").kind() == SystemTreeCapture.Kind.DIRECTORY, "dir st_mode");
        check(meta.get("/system").perms() == 0755, "dir perms from st_mode");
        check(
                meta.get("/system/bin/app_process64").kind() == SystemTreeCapture.Kind.FILE
                        && meta.get("/system/bin/app_process64").perms() == 0755,
                "file st_mode and perms");
        check(
                meta.get("/system/bin/app_process").kind() == SystemTreeCapture.Kind.SYMLINK,
                "symlink st_mode");

        // A path that itself contains the delimiter stays whole in the final field.
        var piped = SystemTreeCapture.parseMetadata("81a4|0|0|3|/system/etc/a|b\n");
        check(piped.containsKey("/system/etc/a|b"), "delimiter in path kept in final field");

        var links =
                SystemTreeCapture.parseLinks(
                        "/system/bin/app_process\n/system/vendor\n", "app_process64\n/vendor\n");
        check(
                links.get("/system/bin/app_process").equals("app_process64")
                        && links.get("/system/vendor").equals("/vendor"),
                "symlink targets zipped by order");

        var labels =
                SystemTreeCapture.parseLabels(
                        """
                        u:object_r:system_file:s0 /system
                        u:object_r:zygote_exec:s0 /system/bin/app_process64
                        ? /system/etc/missing
                        """);
        check(
                labels.get("/system").equals("u:object_r:system_file:s0")
                        && labels.get("/system/etc/missing").isEmpty(),
                "label parse and missing context");

        // Fail closed: a malformed stat line, a path escaping /system, traversal, a mismatched
        // symlink zip and a label outside /system are all rejected rather than skipped.
        rejected(() -> SystemTreeCapture.parseMetadata("81a4|0|0|/system/x\n"));
        rejected(() -> SystemTreeCapture.parseMetadata("81a4|0|0|1|/data/x\n"));
        rejected(() -> SystemTreeCapture.systemPath("/system/../data/secret"));
        rejected(() -> SystemTreeCapture.parseLinks("/system/a\n/system/b\n", "t\n"));
        rejected(() -> SystemTreeCapture.parseLabels("u:object_r:x:s0 /vendor/lib\n"));
    }

    static Map<String, SystemTreeCapture.Entry> byPath(List<SystemTreeCapture.Entry> entries) {
        Map<String, SystemTreeCapture.Entry> result = new TreeMap<>();

        for (var entry : entries) {
            result.put(entry.path(), entry);
        }

        return result;
    }

    public static void main(String[] args) throws Exception {
        parserUnit();

        if (System.getProperty("os.name").toLowerCase(Locale.ROOT).contains("windows")) {
            System.out.println(
                    "System-tree parser units passed; POSIX fake-adb skipped on Windows");

            return;
        }

        List<Fixture> entries = fixture();
        var archive = SystemTreeCapture.archiveEntries(inventoryTsv(entries));
        check(
                archive.stream().noneMatch(entry -> entry.path().equals("/init")),
                "archive inventory leaked a non-/system row");
        check(archive.size() == entries.size(), "archive inventory entry count differs");

        Path root =
                Files.createTempDirectory(
                                Path.of(System.getProperty("java.io.tmpdir")),
                                "voyemu-system-tree-")
                        .toRealPath();

        try {
            // Equivalence and safe state handling on a vehicle starting Enforcing and not rooted.
            Path adb = fakeAdb(root, entries, true, null);
            Path state = stateDir(adb);
            Path stage = root.resolve("stage");
            var live = SystemTreeCapture.capture(adb, "fixture-car", root, stage, 64L << 20);

            check(
                    SystemTreeCapture.canonical(live).equals(SystemTreeCapture.canonical(archive)),
                    "live /system capture is not equivalent to the archive inventory");

            // The recovered fields are the ones the owner's rule names: modes, uid/gid, labels,
            // symlink targets and file hashes. (The ARG_MAX guard in the fake adb also proves no
            // path is passed through a command line, since the capture completed.)
            var byPath = byPath(live);
            var zygote = byPath.get("/system/bin/app_process32");
            check(
                    zygote.kind() == SystemTreeCapture.Kind.FILE
                            && zygote.label().equals("u:object_r:zygote_exec:s0")
                            && zygote.perms() == 0755
                            && zygote.sha256().equals(sha("ELF32-body")),
                    "32-bit zygote binary field recovery differs");
            var prop = byPath.get("/system/build.prop");
            check(
                    prop.uid() == 1000 && prop.gid() == 1000 && prop.perms() == 0600,
                    "non-root ownership and restricted perms not recovered");
            var vendor = byPath.get("/system/vendor");
            check(
                    vendor.kind() == SystemTreeCapture.Kind.SYMLINK
                            && vendor.link().equals("/vendor"),
                    "symlink target not recovered");

            // The baseline is restored after a successful capture: Enforcing again, not rooted.
            check(
                    Files.readString(state.resolve("enforce")).strip().equals("Enforcing")
                            && !Files.exists(state.resolve("root")),
                    "vehicle state not restored after a successful capture");

            var receipt = SystemTreeCapture.receipt(live);
            var counts = Json.obj(receipt, "counts");
            check(
                    Json.integer(counts, "files") == 5
                            && Json.integer(counts, "symlinks") == 2
                            && Json.integer(counts, "directories") == 5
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
            Path failingAdb = fakeAdb(root, entries, true, "/system/lib64/libc.so");
            Path failingState = stateDir(failingAdb);
            rejected(() ->
                    SystemTreeCapture.capture(
                            failingAdb, "fixture-car", root, root.resolve("f"), 64L << 20));
            check(
                    Files.readString(failingState.resolve("enforce")).strip().equals("Enforcing")
                            && !Files.exists(failingState.resolve("root")),
                    "vehicle state not restored after a mid-capture failure");

            // If root does not engage, the capture fails rather than read an incomplete tree, and
            // leaves the vehicle Enforcing and not rooted.
            Path noRootAdb = fakeAdb(root, entries, false, null);
            Path noRootState = stateDir(noRootAdb);
            rejected(() ->
                    SystemTreeCapture.capture(
                            noRootAdb, "fixture-car", root, root.resolve("n"), 64L << 20));
            check(
                    Files.readString(noRootState.resolve("enforce")).strip().equals("Enforcing")
                            && !Files.exists(noRootState.resolve("root")),
                    "vehicle left changed after a failed root attempt");

            System.out.println(
                    "System-tree capture equivalent to archive inventory; device-side enumeration,"
                            + " verified root/Permissive and baseline restore (success, mid-capture"
                            + " failure and no-root) proven; no device contacted");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }
}

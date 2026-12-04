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
 * the fetch archive image, so the two fetch sources stay equivalent. Uses a fake adb that serves a
 * fixture /system; no device is contacted. Pure parsers are checked against realistic toybox
 * output, including the known fields the archive carries that live adb cannot recover.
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
    // label. Covers directories, 32-bit and 64-bit binaries, symlinks, nested libs, and a file
    // with non-root ownership and restricted perms.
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

    /** A fake adb that serves the fixture /system for find, stat, ls -Z and pull. */
    static Path fakeAdb(Path root, List<Fixture> entries) throws Exception {
        StringBuilder paths = new StringBuilder();
        StringBuilder stat = new StringBuilder();
        StringBuilder labels = new StringBuilder();
        StringBuilder pulls = new StringBuilder();

        for (Fixture entry : entries) {
            paths.append(entry.path()).append("\n");
            int stMode = stModeBits(entry.letter()) | entry.perms();
            String name =
                    entry.letter().equals("l")
                            ? "'" + entry.path() + "' -> '" + entry.link() + "'"
                            : "'" + entry.path() + "'";
            long size = entry.letter().equals("f") ? entry.content().length() : 4096;
            stat.append(entry.path())
                    .append("|")
                    .append(Integer.toHexString(stMode))
                    .append("|")
                    .append(entry.uid())
                    .append("|")
                    .append(entry.gid())
                    .append("|")
                    .append(size)
                    .append("|")
                    .append(name)
                    .append("\n");
            labels.append(entry.label()).append(" ").append(entry.path()).append("\n");

            if (entry.letter().equals("f")) {
                pulls.append("      ")
                        .append(entry.path())
                        .append(") printf '%s' '")
                        .append(entry.content())
                        .append("' > \"$5\";;\n");
            }
        }

        String script =
                "#!/bin/sh\n"
                        + "case \"$3\" in\n"
                        + "get-state) printf 'device\\n';;\n"
                        + "root) printf 'restarting adbd as root\\n';;\n"
                        + "pull)\n  case \"$4\" in\n"
                        + pulls
                        + "    *) exit 1;;\n  esac;;\n"
                        + "shell)\n  case \"$4\" in\n"
                        + "    setenforce) : ;;\n"
                        + "    find) cat <<'PATHS'\n"
                        + paths
                        + "PATHS\n;;\n"
                        + "    stat) cat <<'STAT'\n"
                        + stat
                        + "STAT\n;;\n"
                        + "    ls) cat <<'LABELS'\n"
                        + labels
                        + "LABELS\n;;\n"
                        + "    *) exit 1;;\n  esac;;\n"
                        + "*) exit 1;;\nesac\n";
        Path adb = root.resolve("adb-system-fixture");
        Files.writeString(adb, script);
        Files.setPosixFilePermissions(adb, PosixFilePermissions.fromString("rwx------"));

        return adb;
    }

    static void parserUnit() throws Exception {
        // Realistic toybox stat output: a directory, a 64-bit binary and a symlink.
        var meta =
                SystemTreeCapture.parseMetadata(
                        "/system|41ed|0|0|4096|'/system'\n"
                            + "/system/bin/app_process64|81ed|0|0|32|'/system/bin/app_process64'\n"
                            + "/system/bin/app_process|a1ff|0|0|13|'/system/bin/app_process' ->"
                            + " 'app_process64'\n");

        check(meta.get("/system").kind() == SystemTreeCapture.Kind.DIRECTORY, "dir st_mode");
        check(meta.get("/system").perms() == 0755, "dir perms from st_mode");
        check(
                meta.get("/system/bin/app_process64").kind() == SystemTreeCapture.Kind.FILE,
                "file st_mode");
        var link = meta.get("/system/bin/app_process");
        check(
                link.kind() == SystemTreeCapture.Kind.SYMLINK
                        && link.link().equals("app_process64")
                        && link.perms() == 0777,
                "symlink target and perms from stat %N");

        var labels =
                SystemTreeCapture.parseLabels(
                        "u:object_r:system_file:s0 /system\n"
                                + "u:object_r:zygote_exec:s0 /system/bin/app_process64\n"
                                + "? /system/etc/missing\n");
        check(
                labels.get("/system").equals("u:object_r:system_file:s0")
                        && labels.get("/system/etc/missing").isEmpty(),
                "label parse and missing context");

        // A symlink that stat reports without a target, and a path escaping /system, are rejected.
        rejected(() -> SystemTreeCapture.parseMetadata("/system/x|a1ff|0|0|1|'/system/x'\n"));
        rejected(() -> SystemTreeCapture.parseMetadata("/data/x|81a4|0|0|1|'/data/x'\n"));
        rejected(() -> SystemTreeCapture.systemPath("/system/../data/secret"));
        rejected(() -> SystemTreeCapture.parseLabels("u:object_r:x:s0 /vendor/lib\n"));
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
            Path adb = fakeAdb(root, entries);
            Path stage = root.resolve("stage");
            var live = SystemTreeCapture.capture(adb, "fixture-car", root, stage, 64L << 20);

            check(
                    SystemTreeCapture.canonical(live).equals(SystemTreeCapture.canonical(archive)),
                    "live /system capture is not equivalent to the archive inventory");

            // The recovered fields are the ones the owner's rule names: paths, modes, uid/gid,
            // SELinux labels, symlink targets and file hashes.
            Map<String, SystemTreeCapture.Entry> byPath = new TreeMap<>();

            for (var entry : live) {
                byPath.put(entry.path(), entry);
            }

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

            var receipt = SystemTreeCapture.receipt(live);
            var counts = Json.obj(receipt, "counts");
            check(
                    Json.integer(counts, "files") == 5
                            && Json.integer(counts, "symlinks") == 2
                            && Json.integer(counts, "directories") == 5
                            && Json.integer(counts, "other") == 0,
                    "receipt counts differ from the fixture");

            // A fresh capture of the same vehicle yields the identical manifest (deterministic).
            Path stageTwo = root.resolve("stage-two");
            var again = SystemTreeCapture.capture(adb, "fixture-car", root, stageTwo, 64L << 20);
            check(
                    SystemTreeCapture.canonical(again).equals(SystemTreeCapture.canonical(live)),
                    "capture is not deterministic across runs");

            // An emulator serial is rejected: the capture is for a physical vehicle.
            rejected(
                    () -> SystemTreeCapture.capture(adb, "emulator-5554", root, stageTwo, 1 << 20));

            System.out.println(
                    "System-tree capture equivalent to archive inventory; modes, uid/gid,"
                            + " SELinux labels, symlink targets and hashes recovered; no device"
                            + " contacted");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }
}

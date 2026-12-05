package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HexFormat;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/**
 * Captures the whole system partition of a running Free vehicle over adb root and reduces it to the
 * canonical system-base manifest that defines the machine's base by content (path, type, mode,
 * uid/gid, SELinux label, file capability, symlink target and file SHA-256), not by a byte-exact
 * image. The partition is mounted as the root of a system-as-root vehicle, so the capture reads it
 * through a bind mount of / that hides the filesystems mounted on top and shows the mount point
 * directories of the partition itself. The native ext4 reader produces the same manifest text from
 * the update archive image, so the two fetch sources (live vehicle and update.zip) are compared at
 * the content level.
 *
 * <p>The capture reads vehicle storage but never writes it. To read the whole tree it temporarily
 * enables a root adbd and SELinux Permissive and binds / under /dev, a tmpfs, verifies all three
 * engaged (otherwise it fails rather than return a silently incomplete tree), and in every exit
 * path restores the original state: it removes the bind, re-enables Enforcing when the vehicle was
 * Enforcing and drops root when the vehicle was not already rooted, then verifies the restoration.
 * Enumeration runs on the device (find -exec stat/ls/readlink/getfattr) so no path is ever passed
 * through the host command line.
 */
final class SystemTreeCapture {
    /** The entry kinds the base distinguishes; the partition carries no device or socket nodes. */
    enum Kind {
        DIRECTORY,
        FILE,
        SYMLINK,
        OTHER
    }

    /**
     * One canonical manifest entry, at a path inside the partition ("/" for its root). link is set
     * only for a symlink, sha256 only for a file; capability is the normalized file capability or
     * empty.
     */
    record Entry(
            String path,
            Kind kind,
            int perms,
            int uid,
            int gid,
            String link,
            String sha256,
            String label,
            String capability) {}

    /** The order of the manifest: the UTF-8 bytes of the path, as the native ext4 reader sorts. */
    static final Comparator<Entry> ORDER =
            (a, b) ->
                    Arrays.compareUnsigned(
                            a.path().getBytes(StandardCharsets.UTF_8),
                            b.path().getBytes(StandardCharsets.UTF_8));

    /** The tmpfs directory where the capture binds the root of the vehicle. */
    static final String MOUNT = "/dev/voyemu-system";

    // The stat format of one line per path: hex st_mode, uid, gid, size, then the raw path last.
    // The path is last and unquoted, so a path that itself contains the delimiter stays intact in
    // the final field and no quoting has to be parsed. find -exec feeds the paths on the device.
    static final String STAT_FORMAT = "%f|%u|%g|%s|%n";

    static void require(boolean value, String message) {
        Failure.require(value, "SYSTEM_TREE_CAPTURE", message, 3);
    }

    /**
     * The partition path of a device path under the bind mount: MOUNT itself is "/", and MOUNT/x is
     * "/x". Enumeration runs on the device and no path reaches a host shell, so an ordinary
     * filename of any character is kept; only paths outside the bind, path traversal and control
     * characters (which would also break the line protocol) are rejected.
     */
    static String partitionPath(String value) {
        require(
                value.equals(MOUNT) || value.startsWith(MOUNT + "/"),
                "Path outside the system partition rejected");

        for (int i = 0; i < value.length(); i++) {
            require(value.charAt(i) >= 0x20, "Control character in path rejected");
        }

        String path = value.equals(MOUNT) ? "/" : value.substring(MOUNT.length());

        if (!path.equals("/")) {
            for (String part : path.substring(1).split("/", -1)) {
                require(
                        !part.isEmpty() && !part.equals(".") && !part.equals(".."),
                        "Path traversal rejected");
            }
        }

        return path;
    }

    private static long littleEndian(byte[] value, int offset) {
        long result = 0;

        for (int i = 3; i >= 0; i--) {
            result = (result << 8) | (value[offset + i] & 0xFF);
        }

        return result;
    }

    /**
     * Normalizes a security.capability value, given as its lowercase hex bytes, like the native
     * ext4 reader: revision 2, or revision 3 with root id 0, as "permitted=HEX,inheritable=HEX,
     * effective=0|1" with 16 hex digits per set.
     */
    static String capability(String hex) {
        require(hex.matches("([0-9a-f]{2}){20}|([0-9a-f]{2}){24}"), "Malformed file capability");
        byte[] value = HexFormat.of().parseHex(hex);
        long magic = littleEndian(value, 0);
        long revision = magic & 0xFF000000L;
        require(
                (magic & ~0xFF000001L) == 0
                        && (revision == 0x02000000L
                                ? value.length == 20
                                : revision == 0x03000000L
                                        && value.length == 24
                                        && littleEndian(value, 20) == 0),
                "Unsupported file capability");
        long permitted = littleEndian(value, 4) | (littleEndian(value, 12) << 32);
        long inheritable = littleEndian(value, 8) | (littleEndian(value, 16) << 32);

        return String.format(
                Locale.ROOT,
                "permitted=%016x,inheritable=%016x,effective=%d",
                permitted,
                inheritable,
                magic & 1);
    }

    static Kind kindFromStMode(int stMode) {
        return switch (stMode & 0xF000) {
            case 0x4000 -> Kind.DIRECTORY;
            case 0x8000 -> Kind.FILE;
            case 0xA000 -> Kind.SYMLINK;
            default -> Kind.OTHER;
        };
    }

    /** Partial metadata of a path: kind, permission bits, uid and gid. */
    record Metadata(Kind kind, int perms, int uid, int gid) {}

    /**
     * Parses the stat pass "%f|%u|%g|%s|%n": the four fixed numeric fields then the raw path, which
     * is the final field and so is kept whole even if it contains the delimiter. One line per path,
     * keyed by the partition path. A structurally unparseable line fails the whole capture rather
     * than being skipped, so a partial tree is never passed off as complete.
     */
    static Map<String, Metadata> parseMetadata(String stdout) {
        Map<String, Metadata> result = new TreeMap<>();

        for (String raw : stdout.lines().toList()) {
            if (raw.isBlank()) {
                continue;
            }

            // Limit 5 keeps a path containing the delimiter intact in the final field.
            String[] parts = raw.split("\\|", 5);
            require(parts.length == 5, "Malformed stat line: " + raw);
            int stMode;
            int uid;
            int gid;

            try {
                stMode = Integer.parseInt(parts[0], 16);
                uid = Integer.parseInt(parts[1]);
                gid = Integer.parseInt(parts[2]);
                Long.parseLong(parts[3]);
            } catch (NumberFormatException error) {
                throw new Failure("SYSTEM_TREE_CAPTURE", "Non-numeric stat field: " + raw, 3);
            }

            String path = partitionPath(parts[4]);
            require(
                    result.put(
                                    path,
                                    new Metadata(kindFromStMode(stMode), stMode & 0x0FFF, uid, gid))
                            == null,
                    "Duplicate stat path: " + path);
        }

        require(
                result.containsKey("/") && result.size() <= 1 << 20,
                "Bounded partition tree with its root required");

        return result;
    }

    /** Parses the label pass: each line is "<selinux-context> <path>". */
    static Map<String, String> parseLabels(String stdout) {
        Map<String, String> result = new TreeMap<>();

        for (String raw : stdout.lines().toList()) {
            String line = raw.strip();

            if (line.isEmpty()) {
                continue;
            }

            int space = line.indexOf(' ');
            require(space > 0, "Malformed label line");
            String label = line.substring(0, space).strip();
            String path = partitionPath(line.substring(space + 1).strip());
            // A context of "?" or "<none>" means the file carries no SELinux label.
            String resolved = label.equals("?") || label.equals("<none>") ? "" : label;
            require(result.put(path, resolved) == null, "Duplicate label path");
        }

        return result;
    }

    /**
     * Parses the capability pass: each line is "<hex value> <path>" for a file that has one; a line
     * "! <path>" for a file whose capability could not be read fails the capture.
     */
    static Map<String, String> parseCapabilities(String stdout) {
        Map<String, String> result = new TreeMap<>();

        for (String raw : stdout.lines().toList()) {
            if (raw.isBlank()) {
                continue;
            }

            require(
                    !raw.startsWith("! "),
                    "Capability unreadable: "
                            + raw.substring(2)
                            + "; getfattr must work on the vehicle");
            int space = raw.indexOf(' ');
            require(space > 0, "Malformed capability line");
            String path = partitionPath(raw.substring(space + 1));
            require(
                    result.put(path, capability(raw.substring(0, space))) == null,
                    "Duplicate capability path");
        }

        return result;
    }

    /**
     * Zips the symlink enumeration "find MOUNT -type l" with "find ... -exec readlink {} +": the
     * two passes list the symlinks and their targets in the same order, so target i belongs to path
     * i. Correlating by order avoids parsing a combined quoted form. Fails on a length mismatch or
     * an empty target, so a symlink can never silently lose its target.
     */
    static Map<String, String> parseLinks(String pathsStdout, String targetsStdout) {
        List<String> paths = new ArrayList<>();
        List<String> targets = new ArrayList<>();

        for (String raw : pathsStdout.lines().toList()) {
            if (!raw.isBlank()) {
                paths.add(partitionPath(raw));
            }
        }

        for (String raw : targetsStdout.lines().toList()) {
            targets.add(raw);
        }

        require(paths.size() == targets.size(), "Symlink path and target counts differ");
        Map<String, String> result = new TreeMap<>();

        for (int i = 0; i < paths.size(); i++) {
            require(!targets.get(i).isEmpty(), "Empty symlink target: " + paths.get(i));
            require(
                    result.put(paths.get(i), targets.get(i)) == null,
                    "Duplicate symlink path: " + paths.get(i));
        }

        return result;
    }

    /**
     * Joins the metadata, label, capability, symlink-target and pulled-file-hash passes into the
     * canonical entry list. The metadata pass enumerates every path; each must carry a label, every
     * symlink must carry a target and only a symlink may, every file must carry a pulled hash and
     * only a file may, and only a file may carry a capability. Any gap fails, so an incomplete join
     * is never returned.
     */
    static List<Entry> assemble(
            Map<String, Metadata> meta,
            Map<String, String> labels,
            Map<String, String> capabilities,
            Map<String, String> links,
            Map<String, String> hashes) {
        List<Entry> result = new ArrayList<>();

        for (var item : meta.entrySet()) {
            String path = item.getKey();
            Metadata data = item.getValue();
            require(labels.containsKey(path), "Enumerated path missing label: " + path);
            String link = links.get(path);
            String sha = hashes.get(path);

            if (data.kind() == Kind.SYMLINK) {
                require(link != null, "Symlink missing a target: " + path);
            } else {
                require(link == null, "Non-symlink carries a target: " + path);
            }

            if (data.kind() == Kind.FILE) {
                require(sha != null, "File missing a pulled hash: " + path);
            } else {
                require(sha == null, "Non-file carries a hash: " + path);
                require(!capabilities.containsKey(path), "Non-file carries a capability: " + path);
            }

            result.add(
                    new Entry(
                            path,
                            data.kind(),
                            data.perms(),
                            data.uid(),
                            data.gid(),
                            link,
                            sha,
                            labels.get(path),
                            capabilities.getOrDefault(path, "")));
        }

        require(meta.keySet().containsAll(capabilities.keySet()), "Capability of an unknown path");
        result.sort(ORDER);

        return result;
    }

    /**
     * The canonical manifest text, the same as the native ext4 reader writes: one line per entry
     * with the tab-separated kind, permission bits, uid, gid, label, capability, symlink target,
     * SHA-256 and path, the path last. Two equal texts are equivalent bases.
     */
    static String canonical(List<Entry> entries) {
        StringBuilder text = new StringBuilder();

        for (Entry entry : entries) {
            text.append(entry.kind())
                    .append('\t')
                    .append(Integer.toOctalString(entry.perms()))
                    .append('\t')
                    .append(Integer.toUnsignedString(entry.uid()))
                    .append('\t')
                    .append(Integer.toUnsignedString(entry.gid()))
                    .append('\t')
                    .append(entry.label())
                    .append('\t')
                    .append(entry.capability())
                    .append('\t')
                    .append(entry.link() == null ? "" : entry.link())
                    .append('\t')
                    .append(entry.sha256() == null ? "" : entry.sha256())
                    .append('\t')
                    .append(entry.path())
                    .append('\n');
        }

        return text.toString();
    }

    // The device-shell command of each enumeration pass. Each is one argument to "adb shell", so
    // adb hands the whole string to the device shell: the format's delimiter is single-quoted so it
    // is not a device pipe, and find -exec batches the paths on the device. No path is ever a host
    // or device command-line argument of this process.
    static final String FIND_STAT =
            "find " + MOUNT + " -xdev -exec stat -c '" + STAT_FORMAT + "' {} +";
    static final String FIND_LABELS = "find " + MOUNT + " -xdev -exec ls -dZ {} +";
    static final String FIND_LINK_PATHS = "find " + MOUNT + " -xdev -type l";
    static final String FIND_LINK_TARGETS = "find " + MOUNT + " -xdev -type l -exec readlink {} +";
    // getfattr writes the raw value of the attribute and od its hex bytes; a file that carries a
    // capability prints "<hex> <path>". A file without one is told apart by a silent success or the
    // ENODATA error of getfattr ("No data available", or "No such attribute" of attr); any other
    // outcome, such as
    // a missing getfattr, an unsupported option or a denied read, prints "! <path>" and fails the
    // capture instead of passing for a file without a capability.
    static final String FIND_CAPABILITIES =
            "find "
                    + MOUNT
                    + " -xdev -type f -exec sh -c 'for f; do v=$(getfattr -h -n security.capability"
                    + " --only-values \"$f\" 2>/dev/null | od -An -tx1 -v | tr -d \" \\n\"); if ["
                    + " -n \"$v\" ]; then echo \"$v $f\"; else e=$(getfattr -h -n"
                    + " security.capability --only-values \"$f\" 2>&1 >/dev/null); case \"$?:$e\""
                    + " in 0:|*\"No data available\"*|*\"No such attribute\"*) ;; *) echo \"!"
                    + " $f\";; esac; fi; done; true' sh {} +";
    // A leftover directory is not taken over: mkdir fails when it exists.
    static final String MAKE_MOUNT = "mkdir " + MOUNT;
    // The bind shows the partition itself; its build.prop proves it is the system partition.
    static final String BIND =
            "mount -o bind / " + MOUNT + " && [ -f " + MOUNT + "/system/build.prop ] && echo bound";
    static final String UNBIND =
            "umount "
                    + MOUNT
                    + " 2>/dev/null; rmdir "
                    + MOUNT
                    + " && [ ! -e "
                    + MOUNT
                    + " ] && echo released";

    private static String shell(
            Path adb, String serial, Path root, List<String> arguments, boolean allowFailure)
            throws Exception {
        List<String> command = new ArrayList<>(List.of("-s", serial));

        command.addAll(arguments);
        Processes.Result result =
                Processes.run(adb, command, root, Duration.ofMinutes(5), allowFailure);

        return result.stdout();
    }

    private static String line(Path adb, String serial, Path root, String deviceCommand)
            throws Exception {
        return shell(adb, serial, root, List.of("shell", deviceCommand), false).strip();
    }

    /**
     * Restores the recorded baseline and returns the error messages of every step that cannot be
     * verified again, joined, or null on success. Never throws, so it is safe on the path of
     * another propagating exception. Each step runs even when an earlier one fails: it releases the
     * bind directory the capture made, re-enables Enforcing when the vehicle was Enforcing and
     * drops the root adbd when the vehicle was not already rooted.
     */
    private static String restore(
            Path adb, String serial, Path root, boolean wasRoot, String enforce, boolean mounted) {
        List<String> errors = new ArrayList<>();

        try {
            if (mounted && !line(adb, serial, root, UNBIND).equals("released")) {
                errors.add("Vehicle bind directory " + MOUNT + " not released");
            }
        } catch (Exception error) {
            // checkstyle-allow IllegalCatch: the remaining restore steps must still run
            errors.add("Vehicle bind release failed: " + error.getMessage());
        }

        try {
            if (enforce.equals("Enforcing")) {
                shell(adb, serial, root, List.of("shell", "setenforce 1"), true);
            }

            if (!wasRoot) {
                shell(adb, serial, root, List.of("unroot"), true);
                shell(adb, serial, root, List.of("wait-for-device"), true);
            }

            String mode = line(adb, serial, root, "getenforce");
            boolean rooted = line(adb, serial, root, "id -u").equals("0");

            if (!mode.equals(enforce)) {
                errors.add("Vehicle SELinux not restored to " + enforce + " (now " + mode + ")");
            }

            if (rooted != wasRoot) {
                errors.add("Vehicle root adbd state not restored (was rooted=" + wasRoot + ")");
            }
        } catch (Exception error) {
            // checkstyle-allow IllegalCatch: restore must never mask the primary outcome
            errors.add("Vehicle state restore failed: " + error.getMessage());
        }

        return errors.isEmpty() ? null : String.join("; ", errors);
    }

    /**
     * Captures the system partition of the selected vehicle into the canonical manifest, pulling
     * file bytes under stage to hash them. It reads vehicle storage but never writes it: it records
     * the baseline (root adbd and SELinux mode), temporarily enables a root adbd and Permissive and
     * binds / to MOUNT, verifies all engaged (else it fails rather than read an incomplete tree),
     * and in every exit path restores and re-verifies the baseline. Keeps RESERVE bytes free.
     */
    static List<Entry> capture(Path adb, String serial, Path root, Path stage, long reserve)
            throws Exception {
        require(
                adb.isAbsolute() && Files.isRegularFile(adb) && !Files.isSymbolicLink(adb),
                "Pinned native adb required");
        require(
                serial.matches("[A-Za-z0-9][A-Za-z0-9_.:-]*") && !serial.startsWith("emulator-"),
                "Explicit physical vehicle serial required");
        require(
                shell(adb, serial, root, List.of("get-state"), false).strip().equals("device"),
                "Selected physical vehicle is not ready");

        // Record the baseline before changing anything, so it can be restored exactly.
        boolean wasRoot = line(adb, serial, root, "id -u").equals("0");
        String enforce = line(adb, serial, root, "getenforce");
        require(
                enforce.equals("Enforcing") || enforce.equals("Permissive"),
                "Unexpected vehicle SELinux mode: " + enforce);

        List<Entry> captured;
        boolean mounted = false;

        try {
            // Enable a root adbd and Permissive for the read, then verify both actually engaged.
            if (!wasRoot) {
                shell(adb, serial, root, List.of("root"), true);
                shell(adb, serial, root, List.of("wait-for-device"), true);
            }

            shell(adb, serial, root, List.of("shell", "setenforce 0"), true);
            require(
                    line(adb, serial, root, "id -u").equals("0"),
                    "Root adbd did not engage; the whole system tree cannot be read");
            require(
                    line(adb, serial, root, "getenforce").equals("Permissive"),
                    "SELinux did not become Permissive; the system tree would read incompletely");
            shell(adb, serial, root, List.of("shell", MAKE_MOUNT), false);
            mounted = true;
            require(
                    line(adb, serial, root, BIND).equals("bound"),
                    "The system partition did not bind; mount points would hide its directories");

            // Enumerate on the device so no path is passed through a command line of this process.
            Map<String, Metadata> meta =
                    parseMetadata(shell(adb, serial, root, List.of("shell", FIND_STAT), false));
            Map<String, String> labels =
                    parseLabels(shell(adb, serial, root, List.of("shell", FIND_LABELS), false));
            Map<String, String> capabilities =
                    parseCapabilities(
                            shell(adb, serial, root, List.of("shell", FIND_CAPABILITIES), false));
            Map<String, String> links =
                    parseLinks(
                            shell(adb, serial, root, List.of("shell", FIND_LINK_PATHS), false),
                            shell(adb, serial, root, List.of("shell", FIND_LINK_TARGETS), false));

            Storage.directory(stage);
            Map<String, String> hashes = new TreeMap<>();
            long total = 0;

            for (var item : meta.entrySet()) {
                if (item.getValue().kind() != Kind.FILE) {
                    continue;
                }

                String path = item.getKey();
                require(
                        Files.getFileStore(stage).getUsableSpace() >= reserve,
                        "Disk reserve of " + reserve + " bytes required");
                Path target = Storage.confined(stage, path.substring(1));
                Storage.directory(target.getParent());
                // The remote path is one adb-pull argument, never a shell word, so an ordinary
                // filename of any character is pulled safely.
                Processes.run(
                        adb,
                        List.of("-s", serial, "pull", MOUNT + path, target.toString()),
                        root,
                        Duration.ofMinutes(5),
                        false);
                require(
                        Files.isRegularFile(target)
                                && !Files.isSymbolicLink(target)
                                && Files.size(target) <= 1L << 30,
                        "Bounded ordinary pulled file required: " + path);
                total += Files.size(target);
                require(total <= 8L << 30, "System acquisition exceeds 8 GiB in the spike bound");
                hashes.put(path, FilesSupport.hash(target));
            }

            captured = assemble(meta, labels, capabilities, links, hashes);
        } catch (Throwable error) {
            // checkstyle-allow IllegalCatch: every exit path restores the vehicle
            String restoreError = restore(adb, serial, root, wasRoot, enforce, mounted);

            if (restoreError != null) {
                throw new Failure(
                        "SYSTEM_TREE_CAPTURE", error.getMessage() + "; " + restoreError, 3);
            }

            throw error;
        }

        String restoreError = restore(adb, serial, root, wasRoot, enforce, mounted);
        require(restoreError == null, restoreError);

        return captured;
    }

    /** The canonical manifest and its summary counts, for a receipt beside the pulled tree. */
    static Map<String, Object> receipt(List<Entry> entries) {
        Map<String, Object> counts = new LinkedHashMap<>();
        int directories = 0;
        int files = 0;
        int symlinks = 0;
        int other = 0;

        for (Entry entry : entries) {
            switch (entry.kind()) {
                case DIRECTORY -> directories++;
                case FILE -> files++;
                case SYMLINK -> symlinks++;
                default -> other++;
            }
        }

        counts.put("entries", entries.size());
        counts.put("directories", directories);
        counts.put("files", files);
        counts.put("symlinks", symlinks);
        counts.put("other", other);
        Map<String, Object> result = new LinkedHashMap<>();
        result.put("schema", 1);
        result.put("source", "vehicle-system-partition");
        result.put("counts", counts);

        return result;
    }

    private SystemTreeCapture() {}
}

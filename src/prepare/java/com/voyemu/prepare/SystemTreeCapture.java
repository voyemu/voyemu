package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * Captures the full /system tree of a running Free vehicle over adb root and reduces it to the
 * canonical system-base manifest that defines the machine's base by content (path, type, mode,
 * uid/gid, SELinux label, symlink target, and file SHA-256), not by a byte-exact image. The same
 * canonical manifest is read from the inventory of the fetch archive image, so the two fetch
 * sources (live vehicle and update.zip) are compared and proven equivalent at the content level.
 *
 * <p>Read-only on the vehicle: it restarts adbd as root, drops SELinux enforcement for the read,
 * enumerates with find/stat/ls -Z and pulls file bytes. It never writes to the vehicle.
 */
final class SystemTreeCapture {
    /** The entry kinds the base distinguishes; /system carries no device, fifo or socket nodes. */
    enum Kind {
        DIRECTORY,
        FILE,
        SYMLINK,
        OTHER
    }

    /** One canonical manifest entry. link is set only for a symlink, sha256 only for a file. */
    record Entry(
            String path,
            Kind kind,
            int perms,
            int uid,
            int gid,
            String link,
            String sha256,
            String label)
            implements Comparable<Entry> {
        @Override
        public int compareTo(Entry other) {
            return path.compareTo(other.path);
        }
    }

    // The toybox stat format of one line per path: name, hex st_mode, uid, gid, size, quoted name
    // with a symlink target. A single field delimiter that the confined /system charset excludes.
    static final String STAT_FORMAT = "%n|%f|%u|%g|%s|%N";

    static void require(boolean value, String message) {
        Failure.require(value, "SYSTEM_TREE_CAPTURE", message, 3);
    }

    /** A path confined to the /system subtree with the charset of an ordinary Android path. */
    static String systemPath(String value) {
        require(
                value.equals("/system") || value.startsWith("/system/"),
                "Path outside /system rejected");
        require(
                value.matches("/system(?:/[A-Za-z0-9_.+=@~:-]+)*"),
                "Ordinary /system path required");

        for (String part : value.split("/", -1)) {
            require(!part.equals(".") && !part.equals(".."), "Path traversal rejected");
        }

        return value;
    }

    static Kind kindFromStMode(int stMode) {
        return switch (stMode & 0xF000) {
            case 0x4000 -> Kind.DIRECTORY;
            case 0x8000 -> Kind.FILE;
            case 0xA000 -> Kind.SYMLINK;
            default -> Kind.OTHER;
        };
    }

    static Kind kindFromLetter(String letter) {
        return switch (letter) {
            case "d" -> Kind.DIRECTORY;
            case "f" -> Kind.FILE;
            case "l" -> Kind.SYMLINK;
            default -> Kind.OTHER;
        };
    }

    private static String unquote(String value) {
        String trimmed = value.strip();

        if (trimmed.length() >= 2 && trimmed.startsWith("'") && trimmed.endsWith("'")) {
            return trimmed.substring(1, trimmed.length() - 1);
        }

        return trimmed;
    }

    /** Partial metadata of a path: perms, uid, gid, kind and symlink target. */
    record Metadata(Kind kind, int perms, int uid, int gid, String link) {}

    /** Parses the stat pass: one line per path, keyed by the confined /system path. */
    static Map<String, Metadata> parseMetadata(String stdout) {
        Map<String, Metadata> result = new TreeMap<>();

        for (String raw : stdout.lines().toList()) {
            String line = raw.strip();

            if (line.isEmpty()) {
                continue;
            }

            // Split into the fixed first five fields; the quoted name may itself contain " -> ".
            String[] parts = line.split("\\|", 6);
            require(parts.length == 6, "Malformed stat line");
            String path = systemPath(parts[0]);
            int stMode;
            int uid;
            int gid;

            try {
                stMode = Integer.parseInt(parts[1], 16);
                uid = Integer.parseInt(parts[2]);
                gid = Integer.parseInt(parts[3]);
                Long.parseLong(parts[4]);
            } catch (NumberFormatException error) {
                throw new Failure("SYSTEM_TREE_CAPTURE", "Non-numeric stat field", 3);
            }

            Kind kind = kindFromStMode(stMode);
            String name = parts[5];
            int arrow = name.indexOf(" -> ");
            String link = null;

            if (kind == Kind.SYMLINK) {
                require(arrow >= 0, "Symlink without a target");
                link = unquote(name.substring(arrow + 4));
                require(!link.isEmpty(), "Empty symlink target");
            } else {
                require(arrow < 0, "Non-symlink carries a target");
            }

            require(
                    result.put(path, new Metadata(kind, stMode & 0x0FFF, uid, gid, link)) == null,
                    "Duplicate stat path");
        }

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
            String path = systemPath(line.substring(space + 1).strip());
            // A context of "?" or "<none>" means the file carries no SELinux label.
            String resolved = label.equals("?") || label.equals("<none>") ? "" : label;
            require(result.put(path, resolved) == null, "Duplicate label path");
        }

        return result;
    }

    /** The enumerated paths of the find pass, confined and de-duplicated in sorted order. */
    static List<String> parsePaths(String stdout) {
        List<String> result = new ArrayList<>();
        var seen = new java.util.HashSet<String>();

        for (String raw : stdout.lines().toList()) {
            String line = raw.strip();

            if (line.isEmpty()) {
                continue;
            }

            String path = systemPath(line);
            require(seen.add(path), "Duplicate enumerated path");
            result.add(path);
        }

        require(!result.isEmpty() && result.size() <= 1 << 20, "Bounded nonempty /system required");
        result.sort(String::compareTo);

        return result;
    }

    /** Joins the three passes and the pulled-file hashes into the canonical entry list. */
    static List<Entry> assemble(
            List<String> paths,
            Map<String, Metadata> meta,
            Map<String, String> labels,
            Map<String, String> hashes) {
        List<Entry> result = new ArrayList<>();

        for (String path : paths) {
            Metadata data = meta.get(path);
            require(data != null, "Enumerated path missing metadata: " + path);
            require(labels.containsKey(path), "Enumerated path missing label: " + path);
            String sha = null;

            if (data.kind() == Kind.FILE) {
                sha = hashes.get(path);
                require(sha != null, "File missing a pulled hash: " + path);
            } else {
                require(!hashes.containsKey(path), "Non-file carries a hash: " + path);
            }

            result.add(
                    new Entry(
                            path,
                            data.kind(),
                            data.perms(),
                            data.uid(),
                            data.gid(),
                            data.link(),
                            sha,
                            labels.get(path)));
        }

        result.sort(Entry::compareTo);

        return result;
    }

    /**
     * Parses the ext4 inventory of the fetch archive image (the audit tsv: path, type letter, octal
     * perms, uid, gid, size, sha256 or "->target", SELinux label, capability) into the same
     * canonical manifest, restricted to the /system subtree.
     */
    static List<Entry> archiveEntries(String tsv) {
        List<Entry> result = new ArrayList<>();

        for (String raw : tsv.lines().toList()) {
            if (raw.isBlank()) {
                continue;
            }

            String[] c = raw.split("\t", -1);
            require(c.length >= 8, "Malformed inventory row");
            String path = c[0];

            if (!path.equals("/system") && !path.startsWith("/system/")) {
                continue;
            }

            systemPath(path);
            Kind kind = kindFromLetter(c[1]);
            int perms;
            int uid;
            int gid;

            try {
                perms = Integer.parseInt(c[2], 8);
                uid = Integer.parseInt(c[3]);
                gid = Integer.parseInt(c[4]);
            } catch (NumberFormatException error) {
                throw new Failure("SYSTEM_TREE_CAPTURE", "Non-numeric inventory field", 3);
            }

            String shaOrLink = c[6].strip();
            String link = null;
            String sha = null;

            if (kind == Kind.SYMLINK) {
                require(shaOrLink.startsWith("->"), "Inventory symlink without a target");
                link = shaOrLink.substring(2).strip();
                require(!link.isEmpty(), "Empty inventory symlink target");
            } else if (kind == Kind.FILE) {
                require(shaOrLink.matches("[0-9a-f]{64}"), "Inventory file without a SHA-256");
                sha = shaOrLink;
            }

            result.add(new Entry(path, kind, perms, uid, gid, link, sha, c[7].strip()));
        }

        result.sort(Entry::compareTo);

        return result;
    }

    /** A stable text rendering of a manifest; two equal renderings are equivalent bases. */
    static String canonical(List<Entry> entries) {
        StringBuilder text = new StringBuilder();

        for (Entry entry : entries) {
            text.append(entry.path())
                    .append('\t')
                    .append(entry.kind())
                    .append('\t')
                    .append(Integer.toOctalString(entry.perms()))
                    .append('\t')
                    .append(entry.uid())
                    .append('\t')
                    .append(entry.gid())
                    .append('\t')
                    .append(entry.link() == null ? "" : entry.link())
                    .append('\t')
                    .append(entry.sha256() == null ? "" : entry.sha256())
                    .append('\t')
                    .append(entry.label())
                    .append('\n');
        }

        return text.toString();
    }

    private static String shell(
            Path adb, String serial, Path root, List<String> arguments, boolean allowFailure)
            throws Exception {
        List<String> command = new ArrayList<>(List.of("-s", serial));

        command.addAll(arguments);
        Processes.Result result =
                Processes.run(adb, command, root, Duration.ofMinutes(5), allowFailure);

        return result.stdout();
    }

    /**
     * Captures /system from the selected vehicle into the canonical manifest, pulling file bytes
     * under stage to hash them. Read-only on the vehicle. Keeps RESERVE bytes free.
     */
    static List<Entry> capture(Path adb, String serial, Path root, Path stage, long reserve)
            throws Exception {
        require(
                adb.isAbsolute() && Files.isRegularFile(adb) && !Files.isSymbolicLink(adb),
                "Pinned native adb required");
        require(
                serial.matches("[A-Za-z0-9][A-Za-z0-9_.:-]*") && !serial.startsWith("emulator-"),
                "Explicit physical vehicle serial required");

        var ready =
                Processes.run(
                        adb,
                        List.of("-s", serial, "get-state"),
                        root,
                        Duration.ofSeconds(10),
                        false);
        require(ready.stdout().strip().equals("device"), "Selected physical vehicle is not ready");
        // Restart adbd as root and relax enforcement so the full tree reads; both are idempotent
        // and never modify the vehicle's storage.
        shell(adb, serial, root, List.of("root"), true);
        shell(adb, serial, root, List.of("shell", "setenforce", "0"), true);

        List<String> paths =
                parsePaths(shell(adb, serial, root, List.of("shell", "find", "/system"), false));
        List<String> statArguments = new ArrayList<>(List.of("shell", "stat", "-c", STAT_FORMAT));
        statArguments.addAll(paths);
        Map<String, Metadata> meta = parseMetadata(shell(adb, serial, root, statArguments, false));
        List<String> labelArguments = new ArrayList<>(List.of("shell", "ls", "-dZ"));
        labelArguments.addAll(paths);
        Map<String, String> labels = parseLabels(shell(adb, serial, root, labelArguments, false));

        Storage.directory(stage);
        Map<String, String> hashes = new TreeMap<>();
        long total = 0;

        for (String path : paths) {
            Metadata data = meta.get(path);
            require(data != null, "Enumerated path missing metadata: " + path);

            if (data.kind() != Kind.FILE) {
                continue;
            }

            require(
                    Files.getFileStore(stage).getUsableSpace() >= reserve,
                    "Disk reserve of " + reserve + " bytes required");
            Path target = Storage.confined(stage, path.substring(1));
            Storage.directory(target.getParent());
            Processes.run(
                    adb,
                    List.of("-s", serial, "pull", path, target.toString()),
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

        return assemble(paths, meta, labels, hashes);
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
        result.put("source", "vehicle-system-tree");
        result.put("counts", counts);

        return result;
    }

    private SystemTreeCapture() {}
}

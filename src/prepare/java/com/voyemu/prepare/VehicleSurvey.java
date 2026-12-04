package com.voyemu.prepare;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.time.Duration;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.HexFormat;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;

/**
 * Read-only record of how a multimedia reaches its cluster. The survey section of capture.json
 * selects probes; each probe runs a fixed read-only command over adb, and a probe that fails on the
 * vehicle is recorded with its exit code instead of stopping the capture.
 */
final class VehicleSurvey {
    /** Fixed read-only commands that capture.json selects by name. */
    static final Map<String, List<String>> COMMANDS =
            Map.of(
                    "properties", List.of("getprop"),
                    "processes", List.of("ps", "-A"),
                    "services", List.of("service", "list"),
                    "ip-address", List.of("ip", "address"),
                    "ip-rule", List.of("ip", "rule"),
                    "ip-route", List.of("ip", "route", "show", "table", "all"),
                    "ip-neighbour", List.of("ip", "neighbour"),
                    "kernel-log", List.of("dmesg"));

    static final int OUTPUT_LIMIT = 16 << 20, ENDPOINT_LIMIT = 4096;
    static final long TREE_BYTES = 256L << 20, PACKAGE_BYTES = 4L << 30;
    static final int TREE_FILES = 8192;

    /** The exit, the deadline and the bounded output of one probe. */
    static final class Probe {
        private final int exitCode;
        private final boolean timedOut, truncated;
        private final byte[] stdout, stderr;

        Probe(int exitCode, boolean timedOut, boolean truncated, byte[] stdout, byte[] stderr) {
            this.exitCode = exitCode;
            this.timedOut = timedOut;
            this.truncated = truncated;
            this.stdout = stdout.clone();
            this.stderr = stderr.clone();
        }

        int exitCode() {
            return exitCode;
        }

        boolean timedOut() {
            return timedOut;
        }

        boolean truncated() {
            return truncated;
        }

        byte[] stdout() {
            return stdout.clone();
        }

        byte[] stderr() {
            return stderr.clone();
        }
    }

    private VehicleSurvey() {}

    static void require(boolean value, String message) {
        Failure.require(value, "VEHICLE_SURVEY", message, 3);
    }

    /** Whether VALUE is an absolute vehicle path without traversal or shell syntax. */
    static boolean vehiclePath(String value) {
        if (!value.matches(
                "/(?:proc|sys|dev|system|vendor|resc|storage|sdcard|data|private|mnt)"
                        + "(?:/[A-Za-z0-9_.+=@~:,-]+)*")) {
            return false;
        }

        for (String part : value.split("/", -1)) {
            if (part.equals(".") || part.equals("..")) {
                return false;
            }
        }

        return true;
    }

    static boolean ipv4(String value) {
        if (!value.matches("(?:[0-9]{1,3}\\.){3}[0-9]{1,3}")) {
            return false;
        }

        for (String octet : value.split("\\.", -1)) {
            if (Integer.parseInt(octet) > 255) {
                return false;
            }
        }

        return true;
    }

    static List<String> strings(Map<String, Object> survey, String key, int bound) {
        List<String> result = new ArrayList<>();

        if (!survey.containsKey(key)) {
            return result;
        }

        List<Object> values = Json.list(survey.get(key));
        require(values.size() <= bound, "Bounded survey list required: " + key);

        for (Object value : values) {
            require(value instanceof String, "Survey entries must be strings: " + key);
            require(!result.contains(value), "Duplicate survey entry: " + value);
            result.add((String) value);
        }

        return result;
    }

    static void validate(Map<String, Object> survey) {
        try {
            declared(survey);
        } catch (IllegalArgumentException error) {
            throw new Failure("VEHICLE_SURVEY", "Malformed survey: " + error.getMessage(), 3);
        }
    }

    private static void declared(Map<String, Object> survey) {
        for (String key : survey.keySet()) {
            require(
                    List.of(
                                    "commands",
                                    "files",
                                    "listings",
                                    "trees",
                                    "netcat",
                                    "endpoints",
                                    "packages")
                            .contains(key),
                    "Unknown survey probe: " + key);
        }

        for (String command : strings(survey, "commands", COMMANDS.size())) {
            require(COMMANDS.containsKey(command), "Unknown read-only command: " + command);
        }

        for (String key : List.of("files", "listings", "trees")) {
            for (String path : strings(survey, key, key.equals("trees") ? 4 : 128)) {
                require(vehiclePath(path), "Explicit vehicle path required: " + path);
            }
        }

        if (survey.containsKey("endpoints")) {
            require(
                    Json.str(survey, "netcat")
                            .matches("/(?:system|vendor|sbin)(?:/[A-Za-z0-9_.-]+)+"),
                    "Explicit netcat provider on the vehicle required");
            List<Object> endpoints = Json.list(survey.get("endpoints"));
            require(!endpoints.isEmpty() && endpoints.size() <= 8, "Bounded endpoints required");
            HashSet<String> hosts = new HashSet<>();

            for (Object value : endpoints) {
                Map<String, Object> endpoint = Json.object(value);
                require(endpoint.size() == 2, "Endpoint declares host and ports only");
                String host = Json.str(endpoint, "host");
                require(ipv4(host) && hosts.add(host), "Unique IPv4 endpoint required");
                List<Object> ports = Json.list(endpoint.get("ports"));
                require(!ports.isEmpty() && ports.size() <= 32, "Bounded endpoint ports required");
                HashSet<Long> seen = new HashSet<>();

                for (Object port : ports) {
                    require(
                            port instanceof Number number
                                    && number.longValue() == number.doubleValue()
                                    && number.longValue() > 0
                                    && number.longValue() <= 65535
                                    && seen.add(number.longValue()),
                            "Unique TCP port required");
                }
            }
        } else {
            require(!survey.containsKey("netcat"), "Netcat provider without endpoints");
        }

        if (survey.containsKey("packages")) {
            List<Object> packages = Json.list(survey.get("packages"));
            require(!packages.isEmpty() && packages.size() <= 8, "Bounded package sources");

            for (Object value : packages) {
                Map<String, Object> source = Json.object(value);
                require(source.size() == 2, "Package source declares directory and prefix only");
                require(
                        vehiclePath(Json.str(source, "directory"))
                                && Json.str(source, "prefix")
                                        .matches("[A-Za-z0-9][A-Za-z0-9._+-]*"),
                        "Explicit package directory and file name prefix required");
            }
        }
    }

    static byte[] drain(InputStream input, int limit, boolean[] truncated) throws Exception {
        ByteArrayOutputStream value = new ByteArrayOutputStream();
        byte[] buffer = new byte[65536];

        try (input) {
            for (int n; (n = input.read(buffer)) >= 0; ) {
                int kept = Math.min(n, limit - value.size());

                if (kept > 0) {
                    value.write(buffer, 0, kept);
                }

                if (kept < n) {
                    truncated[0] = true;
                }
            }
        } catch (java.io.IOException closed) {
            // The stream closes when a probe past its deadline is destroyed.
        }

        return value.toByteArray();
    }

    /** Runs one bounded probe; a deadline or a large output ends it without failing the capture. */
    static Probe probe(List<String> command, Duration timeout, int limit) throws Exception {
        Process process = new ProcessBuilder(command).start();

        process.getOutputStream().close();
        boolean[] cut = {false}, cutError = {false};
        var out =
                CompletableFuture.supplyAsync(() -> {
                    try {
                        return drain(process.getInputStream(), limit, cut);
                    } catch (Exception error) {
                        // checkstyle-allow IllegalCatch: an unreadable stream ends the probe
                        return new byte[0];
                    }
                });
        var err =
                CompletableFuture.supplyAsync(() -> {
                    try {
                        return drain(process.getErrorStream(), 65536, cutError);
                    } catch (Exception error) {
                        // checkstyle-allow IllegalCatch: an unreadable stream ends the probe
                        return new byte[0];
                    }
                });
        boolean finished = process.waitFor(timeout.toMillis(), TimeUnit.MILLISECONDS);

        if (!finished) {
            process.destroy();

            if (!process.waitFor(3, TimeUnit.SECONDS)) {
                process.destroyForcibly();
                process.waitFor(3, TimeUnit.SECONDS);
            }
        }

        byte[] stdout = out.get(10, TimeUnit.SECONDS), stderr = err.get(10, TimeUnit.SECONDS);

        return new Probe(finished ? process.exitValue() : -1, !finished, cut[0], stdout, stderr);
    }

    static String hash(byte[] bytes) throws Exception {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }

    static List<String> adb(Path adb, String serial, String... arguments) {
        List<String> command = new ArrayList<>(List.of(adb.toString(), "-s", serial));

        command.addAll(List.of(arguments));

        return command;
    }

    /** Stores the output of a probe beside the record; the record keeps its exit and SHA-256. */
    static Map<String, Object> record(
            Path output, String kind, String source, String file, Probe probe) throws Exception {
        Path target = Storage.confined(output, file);

        Storage.directory(target.getParent());
        Files.write(target, probe.stdout());
        Map<String, Object> entry = new LinkedHashMap<>();
        entry.put("kind", kind);
        entry.put("source", source);
        entry.put("file", file);
        entry.put("exit", probe.exitCode());
        entry.put("timed_out", probe.timedOut());
        entry.put("truncated", probe.truncated());
        entry.put("bytes", probe.stdout().length);
        entry.put("sha256", hash(probe.stdout()));

        if (probe.stderr().length > 0) {
            Path errors = Storage.confined(output, file + ".stderr");
            Files.write(errors, probe.stderr());
            entry.put("stderr", file + ".stderr");
        }

        return entry;
    }

    static String local(String vehiclePath) {
        return vehiclePath.equals("/") ? "root" : vehiclePath.substring(1);
    }

    /** Pulls a vehicle tree and keeps it only when it holds bounded ordinary files. */
    static Map<String, Object> tree(Path adb, String serial, Path output, String source)
            throws Exception {
        String file = "trees/" + local(source);
        Path target = Storage.confined(output, file);

        Storage.directory(target.getParent());
        Probe pulled =
                probe(
                        adb(adb, serial, "pull", source, target.toString()),
                        Duration.ofMinutes(5),
                        OUTPUT_LIMIT);
        Map<String, Object> entry = new LinkedHashMap<>();
        entry.put("kind", "tree");
        entry.put("source", source);
        entry.put("file", file);
        entry.put("exit", pulled.exitCode());
        entry.put("timed_out", pulled.timedOut());
        boolean ordinary = Files.isDirectory(target) && !Files.isSymbolicLink(target);
        Map<String, String> hashes = new TreeMap<>();
        long bytes = 0;

        if (ordinary) {
            try (var paths = Files.walk(target)) {
                for (Path path : paths.sorted().toList()) {
                    if (Files.isSymbolicLink(path)
                            || (!Files.isDirectory(path) && !Files.isRegularFile(path))) {
                        ordinary = false;
                        break;
                    }

                    if (Files.isRegularFile(path)) {
                        bytes += Files.size(path);
                        hashes.put(
                                target.relativize(path)
                                        .toString()
                                        .replace(java.io.File.separatorChar, '/'),
                                FilesSupport.hash(path));
                    }

                    if (hashes.size() > TREE_FILES || bytes > TREE_BYTES) {
                        ordinary = false;
                        break;
                    }
                }
            }
        }

        if (!ordinary) {
            if (Files.exists(target, java.nio.file.LinkOption.NOFOLLOW_LINKS)) {
                FilesSupport.removeOwnedTree(target);
            }

            entry.put("kept", false);

            return entry;
        }

        StringBuilder manifest = new StringBuilder();

        for (var item : hashes.entrySet()) {
            manifest.append(item.getValue()).append("  ").append(item.getKey()).append('\n');
        }

        byte[] listing = manifest.toString().getBytes(StandardCharsets.UTF_8);
        Files.write(Storage.confined(output, file + ".sha256"), listing);
        entry.put("kept", true);
        entry.put("files", hashes.size());
        entry.put("bytes", bytes);
        entry.put("sha256", hash(listing));

        return entry;
    }

    /**
     * Opens a TCP connection from the vehicle to an endpoint without sending anything and keeps the
     * bytes the endpoint sends first. A probe still open at its deadline reached the endpoint.
     */
    static Map<String, Object> endpoint(
            Path adb, String serial, Path output, String netcat, String host, long port)
            throws Exception {
        Probe probe =
                probe(
                        adb(
                                adb,
                                serial,
                                "shell",
                                netcat,
                                "nc",
                                "-w",
                                "3",
                                host,
                                Long.toString(port),
                                "</dev/null"),
                        Duration.ofSeconds(8),
                        ENDPOINT_LIMIT);
        var entry =
                record(
                        output,
                        "endpoint",
                        host + ":" + port,
                        "endpoints/" + host + "-" + port,
                        probe);

        entry.put("connected", probe.timedOut() || probe.exitCode() == 0);

        return entry;
    }

    /** Pulls the files of a package LISTING that carry the declared name prefix of SOURCE. */
    static List<Object> packages(
            Path adb,
            String serial,
            Path root,
            Path cluster,
            Map<String, Object> source,
            Probe listing,
            long reserve)
            throws Exception {
        String directory = Json.str(source, "directory"), prefix = Json.str(source, "prefix");
        List<Object> pulled = new ArrayList<>();

        if (listing.exitCode() != 0) {
            return pulled;
        }

        for (String line : new String(listing.stdout(), StandardCharsets.UTF_8).lines().toList()) {
            String name = line.strip();

            if (!name.startsWith(prefix) || !name.matches("[A-Za-z0-9][A-Za-z0-9._+-]*")) {
                continue;
            }

            Path target = Storage.confined(cluster, name);
            require(!Files.exists(target), "Duplicate cluster package name: " + name);
            VehicleCaptureMain.space(root, reserve);
            Probe copy =
                    probe(
                            adb(adb, serial, "pull", directory + "/" + name, target.toString()),
                            Duration.ofMinutes(30),
                            OUTPUT_LIMIT);
            Map<String, Object> entry = new LinkedHashMap<>();
            entry.put("file", name);
            entry.put("source", directory + "/" + name);
            entry.put("exit", copy.exitCode());

            if (copy.exitCode() == 0
                    && Files.isRegularFile(target)
                    && !Files.isSymbolicLink(target)
                    && Files.size(target) <= PACKAGE_BYTES) {
                entry.put("bytes", Files.size(target));
                entry.put("sha256", FilesSupport.hash(target));
            } else {
                Files.deleteIfExists(target);
                entry.put("kept", false);
            }

            pulled.add(entry);
        }

        return pulled;
    }

    /**
     * Runs every probe of SURVEY against the vehicle; OUTPUT receives the probe outputs and
     * survey.json, CLUSTER the pulled cluster packages.
     */
    static Map<String, Object> run(
            Map<String, Object> survey,
            Path adb,
            String serial,
            Path root,
            Path output,
            Path cluster,
            long reserve)
            throws Exception {
        Storage.directory(output);
        Storage.directory(cluster);
        List<Object> records = new ArrayList<>(), packages = new ArrayList<>();

        for (String command : strings(survey, "commands", COMMANDS.size())) {
            List<String> argv = new ArrayList<>(List.of("shell"));
            argv.addAll(COMMANDS.get(command));
            records.add(
                    record(
                            output,
                            "command",
                            String.join(" ", COMMANDS.get(command)),
                            "commands/" + command + ".txt",
                            probe(
                                    adb(adb, serial, argv.toArray(String[]::new)),
                                    Duration.ofSeconds(60),
                                    OUTPUT_LIMIT)));
        }

        for (String path : strings(survey, "files", 128)) {
            records.add(
                    record(
                            output,
                            "file",
                            path,
                            "files/" + local(path),
                            probe(
                                    adb(adb, serial, "shell", "cat", path),
                                    Duration.ofSeconds(30),
                                    OUTPUT_LIMIT)));
        }

        for (String path : strings(survey, "listings", 128)) {
            records.add(
                    record(
                            output,
                            "listing",
                            path,
                            "listings/" + local(path) + ".txt",
                            probe(
                                    adb(adb, serial, "shell", "ls", "-la", path),
                                    Duration.ofSeconds(30),
                                    OUTPUT_LIMIT)));
        }

        for (String path : strings(survey, "trees", 4)) {
            VehicleCaptureMain.space(root, reserve);
            records.add(tree(adb, serial, output, path));
        }

        if (survey.containsKey("endpoints")) {
            String netcat = Json.str(survey, "netcat");

            for (Object value : Json.list(survey.get("endpoints"))) {
                Map<String, Object> endpoint = Json.object(value);

                for (Object port : Json.list(endpoint.get("ports"))) {
                    records.add(
                            endpoint(
                                    adb,
                                    serial,
                                    output,
                                    netcat,
                                    Json.str(endpoint, "host"),
                                    ((Number) port).longValue()));
                }
            }
        }

        if (survey.containsKey("packages")) {
            for (Object value : Json.list(survey.get("packages"))) {
                Map<String, Object> source = Json.object(value);
                String directory = Json.str(source, "directory");
                Probe listing =
                        probe(
                                adb(adb, serial, "shell", "ls", "-1", directory),
                                Duration.ofSeconds(15),
                                1 << 20);
                records.add(
                        record(
                                output,
                                "package-listing",
                                directory,
                                "packages/" + local(directory) + ".txt",
                                listing));
                packages.addAll(packages(adb, serial, root, cluster, source, listing, reserve));
            }
        }

        Map<String, Object> result = new LinkedHashMap<>();
        result.put("schema", 1);
        result.put("vehicle_modified", false);
        result.put("probes", records);
        result.put("packages", packages);
        Files.writeString(
                output.resolve("survey.json"),
                Json.write(result) + "\n",
                java.nio.file.StandardOpenOption.CREATE_NEW,
                java.nio.file.StandardOpenOption.WRITE);

        return result;
    }
}

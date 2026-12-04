package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Proves the standalone read-only cluster survey records what the cluster answers through a fake
 * adb and leaves the published profile untouched: a survey of a ready profile never rewrites
 * profile.json and never writes a cluster draft. No device is contacted.
 */
public final class VehicleSurveyTest {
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
        } catch (Failure | IllegalArgumentException error) {
            failed = true;
        }

        check(failed, "unsafe survey descriptor accepted");
    }

    static Map<String, Object> surveySpec() {
        var endpoint = Map.<String, Object>of("host", "172.16.103.25", "ports", List.of(21, 23));
        var packages =
                Map.<String, Object>of(
                        "directory", "/storage/emulated/0/update", "prefix", "cluster-");
        var survey = new LinkedHashMap<String, Object>();

        survey.put("commands", List.of("properties", "kernel-log"));
        survey.put("files", List.of("/proc/net/tcp"));
        survey.put("listings", List.of("/dev/block"));
        survey.put("trees", List.of("/sys/firmware/devicetree/base"));
        survey.put("netcat", "/system/bin/busybox");
        survey.put("endpoints", List.of(endpoint));
        survey.put("packages", List.of(packages));

        return survey;
    }

    /** The guards keep every survey probe a fixed read-only command on explicit paths. */
    static void surveyGuards() throws Exception {
        VehicleSurvey.validate(surveySpec());

        for (var unsafe :
                List.<Map.Entry<String, Object>>of(
                        Map.entry("commands", List.of("reboot")),
                        Map.entry("files", List.of("/proc/../data/secret")),
                        Map.entry("files", List.of("/proc/version;reboot")),
                        Map.entry("listings", List.of("relative/path")),
                        Map.entry("trees", List.of("/etc")),
                        Map.entry("netcat", "busybox"),
                        Map.entry(
                                "endpoints",
                                List.of(Map.of("host", "172.16.103.256", "ports", List.of(23)))),
                        Map.entry(
                                "endpoints",
                                List.of(Map.of("host", "172.16.103.25", "ports", List.of(70000)))),
                        Map.entry(
                                "packages",
                                List.of(Map.of("directory", "/storage/emulated/0", "prefix", "*"))),
                        Map.entry("shell", "ls"))) {
            var survey = new LinkedHashMap<>(surveySpec());
            survey.put(unsafe.getKey(), unsafe.getValue());
            rejected(() -> VehicleSurvey.validate(survey));
        }

        var withoutNetcat = new LinkedHashMap<>(surveySpec());
        withoutNetcat.remove("netcat");
        rejected(() -> VehicleSurvey.validate(withoutNetcat));
    }

    static String fakeAdb() {
        return """
        #!/bin/sh
        case "$3 $4" in
        'get-state '*) printf 'device\\n';;
        'shell getprop') printf '[ro.board.platform]: [imx8]\\n';;
        'shell dmesg') printf 'dmesg: klogctl: Permission denied\\n' >&2; exit 1;;
        'shell cat') printf 'sl local_address rem_address\\n';;
        'shell ls')
          if [ "$5" = -1 ]; then printf 'cluster-1.0.tar\\nother.zip\\n'
          else printf 'brw------- root root mmcblk0\\n'; fi;;
        'shell /system/bin/busybox')
          case "$9" in
          23) printf 'login: ';;
          *) printf 'nc: can not connect to remote host\\n' >&2; exit 1;;
          esac;;
        'pull /sys/firmware/devicetree/base')
          mkdir -p "$5/imx_shmem_net"
          printf 'fixture-board' > "$5/model"
          printf 'okay' > "$5/imx_shmem_net/status";;
        'pull /storage/emulated/0/update/cluster-1.0.tar') printf 'cluster package' > "$5";;
        *) exit 1;;
        esac
        """;
    }

    static void surveyLeavesProfileUnchanged(Path root, long reserve) throws Exception {
        String profile = "fixture-link";
        Path directory = root.resolve("profiles/" + profile);

        Files.createDirectories(directory);
        var manifest = new LinkedHashMap<String, Object>();
        manifest.put("schema", 1);
        manifest.put("profile", profile);
        manifest.put("survey", surveySpec());
        Path capture = directory.resolve("capture.json");
        Path published = directory.resolve("profile.json");
        Files.writeString(capture, Json.write(manifest));
        // A published profile: the survey must leave it byte-identical and write no cluster draft.
        Files.writeString(published, Json.write(Map.of("schema", 1, "status", "ready")));
        byte[] before = Files.readAllBytes(published);
        Path adb = root.resolve("adb-survey-fixture");
        Files.writeString(adb, fakeAdb());
        Files.setPosixFilePermissions(adb, PosixFilePermissions.fromString("rwx------"));
        var request =
                Map.<String, Object>of(
                        "schema", 1,
                        "root", root.toString(),
                        "profile", profile,
                        "serial", "fixture-car",
                        "adb", adb.toString(),
                        "adb_sha256", FilesSupport.hash(adb),
                        "capture_sha256", FilesSupport.hash(capture));

        var unsafe = new LinkedHashMap<>(request);
        unsafe.put("serial", "emulator-5554");
        rejected(() -> VehicleSurveyMain.run(unsafe, reserve));

        var result = VehicleSurveyMain.run(request, reserve);
        check("vehicle-survey".equals(result.get("source")), "wrong survey source");
        check(
                Boolean.FALSE.equals(result.get("vehicle_modified")),
                "survey claimed a vehicle write");

        // The published profile and any cluster draft are untouched.
        check(
                java.util.Arrays.equals(before, Files.readAllBytes(published)),
                "survey rewrote the published profile.json");
        check(!Files.exists(directory.resolve("profile-qnx.json")), "survey wrote a cluster draft");
        check(
                !Files.exists(root.resolve(".local/profiles/" + profile + "/originals")),
                "survey imported Android originals instead of leaving them to fetch");

        Path recordDir =
                root.resolve(".local/profiles/" + profile).resolve(Json.str(result, "survey"));
        var survey = Json.object(Json.parse(Files.readString(recordDir.resolve("survey.json"))));
        var probes = new HashMap<String, Map<String, Object>>();

        for (Object value : Json.list(survey.get("probes"))) {
            var probe = Json.object(value);
            probes.put(Json.str(probe, "kind") + " " + Json.str(probe, "source"), probe);
        }

        check(probes.size() == 8, "survey skipped a declared probe");
        var kernel = probes.get("command dmesg");
        check(
                Json.integer(kernel, "exit") == 1
                        && Files.readString(recordDir.resolve(Json.str(kernel, "stderr")))
                                .contains("Permission denied"),
                "failing probe stopped the survey or lost its error");
        var listening = probes.get("endpoint 172.16.103.25:23");
        var closed = probes.get("endpoint 172.16.103.25:21");
        check(
                Boolean.TRUE.equals(listening.get("connected"))
                        && Files.readString(recordDir.resolve(Json.str(listening, "file")))
                                .equals("login: ")
                        && Boolean.FALSE.equals(closed.get("connected")),
                "endpoint state or banner differs from the vehicle");
        var tree = probes.get("tree /sys/firmware/devicetree/base");
        check(
                Boolean.TRUE.equals(tree.get("kept")) && Json.integer(tree, "files") == 2,
                "device tree not kept as pulled");
        Path cluster = root.resolve(".local/profiles/" + profile + "/cluster");
        check(
                Files.readString(cluster.resolve("cluster-1.0.tar")).equals("cluster package")
                        && !Files.exists(cluster.resolve("other.zip")),
                "cluster package missing or not selected by its prefix");
    }

    public static void main(String[] args) throws Exception {
        surveyGuards();

        if (System.getProperty("os.name").toLowerCase(Locale.ROOT).contains("windows")) {
            System.out.println("Survey guards passed; POSIX fixture skipped on Windows");

            return;
        }

        Path root =
                Files.createTempDirectory(
                                Path.of(System.getProperty("java.io.tmpdir")),
                                "voyemu-survey-fixture-")
                        .toRealPath();

        try {
            // The fixture pulls a few bytes; a 64 MiB reserve keeps the check on any disk.
            surveyLeavesProfileUnchanged(root, 64L << 20);
            System.out.println("Cluster survey left the published profile byte-identical");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }

    private VehicleSurveyTest() {}
}

package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.TimeUnit;

public final class VehicleCaptureTest {
    private static final long RESERVE = 64L << 20;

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

        check(failed, "unsafe capture accepted");
    }

    static Map<String, Object> spec(String profile) {
        return Map.of(
                "schema",
                1,
                "profile",
                profile,
                "android",
                List.of(
                        Map.of(
                                "name",
                                "Fixture",
                                "file",
                                "app.apk",
                                "source",
                                Map.of("package", "com.fixture.app"))),
                "qnx",
                Map.of(
                        "host",
                        "172.16.100.22",
                        "port",
                        8000,
                        "images",
                        List.of(
                                Map.of(
                                        "file",
                                        "ifs2_recovery_la.img",
                                        "partitionLabel",
                                        "ifs2_recovery"))));
    }

    /** Every source manifest that declares a cluster capture passes the guards of the helper. */
    static void sourceManifests(Path root) throws Exception {
        int captures = 0;

        try (var entries = Files.list(root.resolve("profiles"))) {
            for (Path directory : entries.sorted().toList()) {
                Path capture = directory.resolve("capture.json");

                if (!Files.isRegularFile(capture)) {
                    continue;
                }

                var manifest = Json.object(Json.parse(Files.readString(capture)));

                if (manifest.containsKey("qnx")) {
                    VehicleCaptureMain.validate(manifest, directory.getFileName().toString());
                    captures++;
                }
            }
        }

        check(captures > 0, "no source manifest declares a cluster capture");
    }

    /**
     * Captures the cluster of a ready profile without one through a fake adb whose nc speaks the
     * read-only qconn file service, and checks the draft that fetch keeps without a cluster.
     */
    static void clusterCapture(Path root, long reserve) throws Exception {
        String profile = "fixture-ready";
        Path directory = root.resolve("profiles/" + profile);

        Files.createDirectories(directory);
        var images = List.of("hyp", "ifs2", "system");
        var declared = new java.util.ArrayList<Object>();

        for (String image : images) {
            declared.add(
                    Map.of("file", image + "_la.img", "vehiclePath", "/dev/disk/" + image + "_a"));
        }

        var manifest = new LinkedHashMap<String, Object>(spec(profile));
        manifest.put("qnx", Map.of("host", "172.16.100.22", "port", 8000, "images", declared));
        Path capture = directory.resolve("capture.json"), draft = directory.resolve("profile.json");
        Files.writeString(capture, Json.write(manifest));
        Files.writeString(
                draft,
                Json.write(
                        Map.of(
                                "schema",
                                1,
                                "status",
                                "ready",
                                "original",
                                Map.of(
                                        "Fixture",
                                        Map.of(
                                                "file",
                                                "app.apk",
                                                "source",
                                                Map.of("package", "com.fixture.app"),
                                                "sha256",
                                                "0".repeat(64))))));
        Path adb = root.resolve("adb-qconn-fixture");
        Files.writeString(
                adb,
                """
                #!/bin/sh
                case "$3 $4" in
                'get-state '*) printf 'device\\n';;
                'shell -T')
                  printf 'QCONN\\r\\n'
                  while IFS= read -r line; do
                    case "$line" in
                    'service file') printf 'OK\\r\\n<qconn-file> ';;
                    o:*) path=${line#o:\\"}; path=${path%%\\"*}
                      body=$(printf '%s' "${path#/dev/disk/}" | cut -c1-4)
                      printf 'o:3:81a4:4:"%s"\\r\\n<qconn-file> ' "$path";;
                    r:*) printf 'o:4:0:0\\r\\n%s<qconn-file> ' "$body";;
                    c:*) printf 'o\\r\\n<qconn-file> ';;
                    *) exit 1;;
                    esac
                  done;;
                'shell pm') printf 'package:/system/app/fixture.apk\\n';;
                'pull '*) printf 'acquired fixture bytes' > "$5";;
                *) exit 1;;
                esac
                """);
        Files.setPosixFilePermissions(adb, PosixFilePermissions.fromString("rwx------"));
        var request =
                Map.<String, Object>of(
                        "schema",
                        1,
                        "root",
                        root.toString(),
                        "profile",
                        profile,
                        "serial",
                        "fixture-car",
                        "adb",
                        adb.toString(),
                        "adb_sha256",
                        FilesSupport.hash(adb),
                        "capture_sha256",
                        FilesSupport.hash(capture),
                        "draft_sha256",
                        FilesSupport.hash(draft));
        var result = VehicleCaptureMain.run(request, reserve);
        check(
                Json.list(result.get("missing_qnx_roles")).isEmpty(),
                "declared cluster role missing");
        var qnx = Json.object(Json.parse(Files.readString(directory.resolve("profile-qnx.json"))));
        var originals = Json.obj(qnx, "originals");
        check(
                Json.str(qnx, "status").equals("incomplete")
                        && !qnx.containsKey("hardware_adapter")
                        && originals.size() == images.size(),
                "cluster capture draft declares a buildable cluster");

        for (String image : images) {
            Path captured =
                    root.resolve(".local/profiles/" + profile + "/qnx/" + image + "_la.img");
            check(
                    Files.readString(captured).equals((image + "_a").substring(0, 4))
                            && Json.str(Json.obj(originals, image + "_la.img"), "sha256")
                                    .equals(FilesSupport.hash(captured)),
                    "captured cluster image or its pin differs from the vehicle partition");
        }
    }

    private static Path interruptCapture(Path root, Map<String, Object> request) throws Exception {
        Path input = root.resolve("capture-fixture-request.json");
        Path hold = root.resolve("capture-fixture-hold");
        Path ready = root.resolve("capture-fixture-ready");

        Files.writeString(input, Json.write(request));
        Files.createFile(hold);
        var java = Path.of(System.getProperty("java.home"), "bin", "java");
        Process capture =
                new ProcessBuilder(
                                java.toString(),
                                "-cp",
                                System.getProperty("java.class.path"),
                                VehicleCaptureTest.class.getName(),
                                "--hold-capture",
                                input.toString())
                        .inheritIO()
                        .start();

        try {
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(10);

            while (!Files.isRegularFile(ready)
                    && capture.isAlive()
                    && System.nanoTime() < deadline) {
                Thread.sleep(20);
            }

            check(Files.isRegularFile(ready), "child capture never reached fake adb");
            var concurrent = new LinkedHashMap<>(request);
            concurrent.put("serial", "fixture-other-car");

            try {
                VehicleCaptureMain.run(concurrent, RESERVE);
                throw new AssertionError("capture replaced a live owner");
            } catch (Failure busy) {
                check(
                        "Capture already active".equals(busy.getMessage()),
                        "capture refused the competing attempt for another reason");
            }

            Path stage;

            try (var entries = Files.list(root.resolve(".local/work/tmp"))) {
                stage = entries.findFirst().orElseThrow();
            }

            Path evidence = stage.resolve("interrupted-capture.json");
            Files.writeString(evidence, "retain interrupted capture");
            capture.destroyForcibly();
            check(capture.waitFor(5, TimeUnit.SECONDS), "child capture did not exit");

            return evidence;
        } finally {
            capture.destroyForcibly();
            Files.deleteIfExists(hold);
        }
    }

    private static void foreignLock(Path root, Map<String, Object> request, Path original)
            throws Exception {
        Path lock = root.resolve(".local/profiles/fixture-a11.capture.lock");

        Files.createDirectory(lock);
        Path legacyOwner = lock.resolve("owner.json");
        Files.writeString(legacyOwner, "legacy owner");
        rejected(() -> VehicleCaptureMain.run(request, RESERVE));
        check(Files.readString(legacyOwner).equals("legacy owner"), "legacy owner was replaced");
        Files.delete(legacyOwner);
        Files.delete(lock);
        Files.createSymbolicLink(lock, original);
        rejected(() -> VehicleCaptureMain.run(request, RESERVE));
        check(Files.isSymbolicLink(lock), "foreign symlink replaced");
        Files.delete(lock);
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2 && "--hold-capture".equals(args[0])) {
            VehicleCaptureMain.run(
                    Json.object(Json.parse(Files.readString(Path.of(args[1])))), RESERVE);

            return;
        }

        sourceManifests(Path.of(args[0]));
        var valid = spec("fixture-a11");

        VehicleCaptureMain.validate(valid, "fixture-a11");
        rejected(() -> VehicleCaptureMain.validate(valid, "another-profile"));
        rejected(() -> VehicleCaptureMain.relative("../escape"));
        rejected(() -> VehicleCaptureMain.relative("a//b"));
        rejected(() ->
                VehicleCaptureMain.members(
                        "/system/framework", "/system/framework/a.jar\n/data/escape\n"));
        rejected(() ->
                VehicleCaptureMain.members(
                        "/system/framework", "/system/framework/A.jar\n/system/framework/a.jar\n"));
        check(!VehicleCaptureMain.remote("/system/../data/app.apk"), "remote traversal accepted");

        if (System.getProperty("os.name").toLowerCase(Locale.ROOT).contains("windows")) {
            System.out.println("Capture manifest guards passed; POSIX fixture skipped on Windows");

            return;
        }

        Path root =
                Files.createTempDirectory(
                                Path.of(System.getProperty("java.io.tmpdir")),
                                "voyemu-capture-fixture-")
                        .toRealPath();

        try {
            Path directory = root.resolve("profiles/fixture-a11");
            Files.createDirectories(directory);
            Path capture = directory.resolve("capture.json"),
                    draft = directory.resolve("profile.json");
            Files.writeString(capture, Json.write(valid));
            Files.writeString(draft, Json.write(Map.of("schema", 1, "original", Map.of())));
            Path adb = root.resolve("adb-fixture");
            Files.writeString(
                    adb,
                    """
                    #!/bin/sh
                    case "$3" in
                    get-state)
                      if [ "$2" = fixture-car ] && [ -f capture-fixture-hold ]; then
                        touch capture-fixture-ready
                        for i in 1 2 3 4 5 6 7 8 9 10; do
                          [ -f capture-fixture-hold ] || break
                          sleep 1
                        done
                      fi
                      echo device;;
                    shell) echo package:/system/app/fixture.apk;;
                    pull) printf 'acquired fixture bytes' > "$5";;
                    *) exit 1;;
                    esac
                    """);
            Files.setPosixFilePermissions(adb, PosixFilePermissions.fromString("rwx------"));
            Path old = root.resolve(".local/profiles/fixture-a11/originals/old.apk");
            Files.createDirectories(old.getParent());
            Files.writeString(old, "preserve original");
            Map<String, Object> request =
                    new LinkedHashMap<>(
                            Map.of(
                                    "schema",
                                    1,
                                    "root",
                                    root.toString(),
                                    "profile",
                                    "fixture-a11",
                                    "serial",
                                    "fixture-car",
                                    "adb",
                                    adb.toString(),
                                    "adb_sha256",
                                    FilesSupport.hash(adb),
                                    "capture_sha256",
                                    FilesSupport.hash(capture),
                                    "draft_sha256",
                                    FilesSupport.hash(draft)));
            var unsafe = new LinkedHashMap<>(request);
            unsafe.put("serial", "emulator-5554");
            // The fixture pulls a few bytes; a 64 MiB reserve keeps the check on any disk.
            rejected(() -> VehicleCaptureMain.run(unsafe, RESERVE));
            foreignLock(root, request, old);
            Path interruptedEvidence = interruptCapture(root, request);
            var result = VehicleCaptureMain.run(request, RESERVE);
            check(
                    Files.readString(interruptedEvidence).equals("retain interrupted capture"),
                    "retry removed another capture's evidence");
            check(
                    Boolean.FALSE.equals(result.get("vehicle_modified"))
                            && Boolean.FALSE.equals(result.get("runtime_accepted")),
                    "capture overclaimed vehicle/runtime changes");
            check(
                    Json.list(result.get("missing_qnx_roles"))
                            .equals(List.of("ifs2_recovery_la.img")),
                    "unresolved recovery silently guessed");
            check(
                    Files.readString(root.resolve(".local/profiles/fixture-a11/originals/app.apk"))
                            .equals("acquired fixture bytes"),
                    "adb pull output changed");
            check(Files.readString(old).equals("preserve original"), "prior owner originals lost");
            check(
                    !Files.exists(root.resolve(".local/inputs-preserved")),
                    "capture created an implicit backup");
            Path imported = root.resolve(".local/profiles/fixture-a11/originals/app.apk");
            Path conflict = root.resolve("conflict");
            Files.createDirectory(conflict);
            Files.writeString(conflict.resolve("app.apk"), "different acquisition");
            rejected(() -> VehicleCaptureMain.validateImport(conflict, imported.getParent()));
            check(
                    Files.readString(imported).equals("acquired fixture bytes"),
                    "conflicting capture overwrote original");
            var updated = Json.object(Json.parse(Files.readString(draft)));
            check(
                    Json.str(Json.obj(Json.obj(updated, "original"), "Fixture"), "sha256")
                            .equals(
                                    FilesSupport.hash(
                                            root.resolve(
                                                    ".local/profiles/fixture-a11/originals/app.apk"))),
                    "new draft SHA missing");
            var qnx =
                    Json.object(
                            Json.parse(Files.readString(directory.resolve("profile-qnx.json"))));
            check(
                    Json.str(qnx, "status").equals("incomplete")
                            && Json.obj(qnx, "originals").isEmpty(),
                    "missing QNX roles falsely became a runnable profile");

            try (var files = Files.list(root.resolve(".local/profiles/fixture-a11"))) {
                check(
                        files.filter(p -> p.getFileName().toString().startsWith("capture-cluster-"))
                                        .count()
                                == 1,
                        "capture provenance not retained beside inputs");
            }

            request.put("draft_sha256", FilesSupport.hash(draft));
            var subsequent = VehicleCaptureMain.run(request, RESERVE);
            check(
                    Files.isRegularFile(Path.of(Json.str(subsequent, "receipt"))),
                    "a successful capture kept the lock");
            clusterCapture(root, RESERVE);
            System.out.println(
                    "Capture guards, fake-adb acquisition, new SHA, unresolved recovery,"
                            + " qconn cluster draft and originals preservation passed; no device"
                            + " contacted");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }
}

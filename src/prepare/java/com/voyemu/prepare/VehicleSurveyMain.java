package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.UUID;

/**
 * Process entry for the standalone read-only cluster survey. It reaches the cluster of a published
 * profile from the selected vehicle and records what answers, beside the ordinary pinned-originals
 * import that fetch runs; it never writes to the vehicle, and it never touches profile.json or
 * profile-qnx.json, so a survey leaves a published profile unchanged.
 */
public final class VehicleSurveyMain {
    static void require(boolean value, String message) {
        Failure.require(value, "VEHICLE_SURVEY", message, 3);
    }

    static Map<String, Object> run(Map<String, Object> request) throws Exception {
        return run(request, 20L << 30);
    }

    /** Runs a survey that keeps RESERVE bytes free; tests pass a reserve sized to their fixture. */
    static Map<String, Object> run(Map<String, Object> request, long reserve) throws Exception {
        require(Json.integer(request, "schema") == 1, "Schema1 required");
        String profile = Json.str(request, "profile");
        String serial = Json.str(request, "serial");
        require(
                profile.matches("[a-z0-9][a-z0-9._-]+")
                        && serial.matches("[A-Za-z0-9][A-Za-z0-9_.:-]*")
                        && !serial.startsWith("emulator-"),
                "Explicit physical vehicle serial required");
        Path root = Path.of(Json.str(request, "root"));
        require(
                root.isAbsolute() && root.toRealPath().equals(root),
                "Canonical project root required");
        Storage.confined(root, ".");
        Path directory = Storage.confined(root, "profiles/" + profile);
        Path capture = directory.resolve("capture.json");
        require(
                FilesSupport.hash(capture).equals(Json.str(request, "capture_sha256")),
                "Capture input changed");
        Map<String, Object> spec = Json.object(Json.parse(Files.readString(capture)));
        require(
                Json.integer(spec, "schema") == 1 && Json.str(spec, "profile").equals(profile),
                "Capture identity mismatch");
        require(spec.containsKey("survey"), "Profile declares no cluster survey");
        VehicleSurvey.validate(Json.obj(spec, "survey"));
        Path adb = Path.of(Json.str(request, "adb"));
        require(
                adb.isAbsolute() && FilesSupport.hash(adb).equals(Json.str(request, "adb_sha256")),
                "Pinned native adb required");
        Storage.confined(adb, ".");
        Path local = root.resolve(".local");
        Storage.directory(local.resolve("build/tmp"));
        Storage.directory(local.resolve("profiles"));
        VehicleCaptureMain.space(root, reserve);

        var ready =
                Processes.run(
                        adb,
                        java.util.List.of("-s", serial, "get-state"),
                        root,
                        java.time.Duration.ofSeconds(10),
                        false);
        require(ready.stdout().strip().equals("device"), "Selected physical vehicle is not ready");
        String token = UUID.randomUUID().toString();
        Path output = local.resolve("profiles/" + profile);
        Storage.directory(output);
        Map<String, Object> survey =
                VehicleSurvey.run(
                        Json.obj(spec, "survey"),
                        adb,
                        serial,
                        root,
                        output.resolve("survey-" + token),
                        output.resolve("cluster"),
                        reserve);
        require(
                FilesSupport.hash(capture).equals(Json.str(request, "capture_sha256")),
                "Capture input changed during survey");
        Map<String, Object> result = new LinkedHashMap<>();
        result.put("schema", 1);
        result.put("profile", profile);
        result.put("source", "vehicle-survey");
        result.put("vehicle_modified", false);
        result.put("survey", "survey-" + token);
        result.put("cluster_packages", survey.get("packages"));
        result.put("probes", ((java.util.List<?>) survey.get("probes")).size());

        return result;
    }

    public static void main(String[] args) {
        try {
            require(args.length == 2, "VehicleSurveyMain REQUEST.json RESULT.json");
            Path input = Path.of(args[0]);
            require(input.isAbsolute() && Files.size(input) <= 131072, "Bounded request required");
            Map<String, Object> request = Json.object(Json.parse(Files.readString(input)));
            Path result = Path.of(args[1]);
            require(
                    result.isAbsolute()
                            && result.startsWith(
                                    Path.of(Json.str(request, "root")).resolve(".local/build/tmp")),
                    "Result must be project-local");
            Storage.confined(result, ".");
            Files.writeString(
                    result, Json.write(run(request)) + "\n", StandardOpenOption.CREATE_NEW);
            System.out.println("Cluster survey completed read-only; record retained");
        } catch (Failure error) {
            System.err.println(error.code + ": " + error.getMessage());
            System.exit(error.exitCode);
        } catch (Throwable error) {
            // checkstyle-allow IllegalCatch: process boundary reports every failure
            PreparationMain.diagnostic(error, System.err);
            System.exit(1);
        }
    }

    private VehicleSurveyMain() {}
}

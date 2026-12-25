package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * The Original Navi OEM preparation recipes on real payload JARs, read in place: QGAPI
 * audio-consumer, then the profile's VIN guard and, for a QGAPI-routed profile, the embedded
 * vehicle guard; the separate QGVehicle guard runs for the profile that ships one, for both
 * resolved Android 11 targets. A foreign pin or ABI is rejected before rebuilding.
 */
public final class OriginalNaviOemRecipesTest {
    interface Action {
        void run() throws Exception;
    }

    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static boolean rejected(Action action) throws Exception {
        try {
            action.run();
        } catch (Failure expected) {
            return true;
        }

        return false;
    }

    private static Set<String> dexClasses(Path file) throws Exception {
        Set<String> names = new TreeSet<>();

        for (var type :
                new DexBackedDexFile(Opcodes.forApi(30), Files.readAllBytes(file)).getClasses()) {
            names.add(type.getType());
        }

        return names;
    }

    private static Set<String> helperClasses(List<Path> added) throws Exception {
        Set<String> names = new TreeSet<>();

        for (Path dex : added) {
            names.addAll(dexClasses(dex));
        }

        return names;
    }

    private record Context(
            Path root,
            Path platform,
            String profileId,
            Map<String, Object> data,
            ProfileRegistry.Profile profile,
            Map<String, Object> metadata,
            Path recipeRoot,
            Path qgapi,
            Path vehicle) {
        Toolchains tools() throws Exception {
            return new Toolchains(
                    null,
                    Map.of(),
                    root.resolve(".local/toolchains/native-sdk"),
                    null,
                    null,
                    platform);
        }

        PatchTarget.Patch patch(
                Map<String, byte[]> entries,
                List<Path> added,
                Path dir,
                String reference,
                Path input)
                throws Exception {
            return new PatchTarget.Patch(
                    profile,
                    30,
                    "arm64-v8a",
                    tools(),
                    "jar",
                    reference,
                    input,
                    dir,
                    dir.resolve("decoded"),
                    Map.of(),
                    entries,
                    null,
                    Map.of(),
                    added,
                    new LinkedHashMap<>());
        }
    }

    private static Context context(
            Path root, Path platform, String profileId, String target, Path qgapi, Path vehicle)
            throws Exception {
        var data = OriginalNaviFixture.resolved(root, profileId, target);
        var profile =
                new ProfileRegistry.Profile(
                        profileId, "", data, "voyemu/profiles/" + profileId + "/", root);

        return new Context(
                root,
                platform,
                profileId,
                data,
                profile,
                ProfileRegistry.patchMetadata(profile),
                root.resolve("profiles/" + profileId),
                qgapi,
                vehicle);
    }

    private static void validateStep(
            Context ctx, String step, Map<String, byte[]> entries, List<Path> added, Path dir)
            throws Exception {
        Map<String, Object> metadata = Json.object(ctx.metadata().get(step));
        Path stepRoot =
                step.equals("original-navi-vin.json") || step.equals("original-navi-vehicle.json")
                        ? Storage.confined(
                                ctx.recipeRoot().getParent(), "common-qinggan-11/patches")
                        : ProfileRegistry.path(ctx.recipeRoot(), "patches", step).getParent();
        var patch =
                ctx.patch(
                        entries,
                        added,
                        dir,
                        step.equals("original-navi-vehicle.json")
                                ? vehicleInput(ctx)
                                : "original:QGAPI",
                        step.equals("original-navi-vehicle.json") ? vehicleJar(ctx) : ctx.qgapi());
        Map<String, Object> constants = Json.object(metadata.get("constants"));
        var target = new PatchTarget(patch, stepRoot, constants, true);

        Recipes.validateApi30(step, metadata, target);
    }

    private static void applyStep(
            Context ctx, String step, Map<String, byte[]> entries, List<Path> added, Path dir)
            throws Exception {
        Map<String, Object> metadata = Json.object(ctx.metadata().get(step));
        Path stepRoot =
                step.equals("original-navi-vin.json") || step.equals("original-navi-vehicle.json")
                        ? Storage.confined(
                                ctx.recipeRoot().getParent(), "common-qinggan-11/patches")
                        : ProfileRegistry.path(ctx.recipeRoot(), "patches", step).getParent();
        var patch =
                ctx.patch(
                        entries,
                        added,
                        dir,
                        step.equals("original-navi-vehicle.json")
                                ? vehicleInput(ctx)
                                : "original:QGAPI",
                        step.equals("original-navi-vehicle.json") ? vehicleJar(ctx) : ctx.qgapi());
        Map<String, Object> constants = Json.object(metadata.get("constants"));
        var target = new PatchTarget(patch, stepRoot, constants, false);

        Recipes.apply(step, metadata, target);
    }

    // The vehicle guard follows the QGVehicle JAR of the profile that ships one, and rides the
    // QGAPI JAR otherwise.
    private static boolean vehicleExternal(Context ctx) {
        return Json.obj(ctx.data(), "original").containsKey("QGVehicle");
    }

    private static String vehicleInput(Context ctx) {
        return vehicleExternal(ctx) ? "original:QGVehicle" : "original:QGAPI";
    }

    private static Path vehicleJar(Context ctx) {
        return vehicleExternal(ctx) ? ctx.vehicle() : ctx.qgapi();
    }

    private static void runQapi(Context ctx, String target, Path work) throws Exception {
        Path dir = work.resolve("qgapi-" + target);

        Files.createDirectories(dir);
        var entries = NativeCore.entries(ctx.qgapi());
        var before = NativeCore.hash(entries.get("classes.dex"));
        var added = new ArrayList<Path>();
        boolean external = vehicleExternal(ctx);
        List<String> steps =
                external
                        ? List.of("api30-audio-consumer.json", "original-navi-vin.json")
                        : List.of(
                                "api30-audio-consumer.json",
                                "original-navi-vin.json",
                                "original-navi-vehicle.json");

        for (String step : steps) {
            validateStep(ctx, step, entries, added, dir);
        }

        for (String step : steps) {
            applyStep(ctx, step, entries, added, dir);
        }

        check(
                !NativeCore.hash(entries.get("classes.dex")).equals(before),
                "QGAPI DEX stayed unchanged");
        check(
                OriginalNaviVinGuard.classes(entries.get("classes.dex"))
                        .containsKey(OriginalNaviVinGuard.OWNER),
                "VIN owner class missing");
        Set<String> helpers = helperClasses(added);
        check(
                helpers.contains("Lcom/voyemu/qgapi/BrokerVin;")
                        && (external || helpers.contains("Lcom/voyemu/qgapi/VehicleBroker;"))
                        && helpers.stream()
                                .allMatch(h ->
                                        h.equals("Lcom/voyemu/qgapi/BrokerVin;")
                                                || h.equals("Lcom/voyemu/qgapi/VehicleBroker;")
                                                || h.startsWith("Lcom/voyemu/qgapi/BrokerVin$")
                                                || h.startsWith(
                                                        "Lcom/voyemu/qgapi/VehicleBroker$")),
                "VIN helper isolation differs: " + helpers);

        if (!external) {
            checkNvramPatched(ctx, entries.get("classes.dex"));
        }

        var wrongPin = new HashMap<String, Object>(ctx.data());
        var originalMap = new HashMap<String, Object>(Json.obj(wrongPin, "original"));
        var qgapiMap = new HashMap<String, Object>(Json.object(originalMap.get("QGAPI")));
        qgapiMap.put("sha256", "0".repeat(64));
        originalMap.put("QGAPI", qgapiMap);
        wrongPin.put("original", originalMap);
        var mutatedProfile =
                new ProfileRegistry.Profile(
                        ctx.profileId(),
                        "",
                        wrongPin,
                        "voyemu/profiles/" + ctx.profileId() + "/",
                        ctx.root());
        var mutated =
                new Context(
                        ctx.root(),
                        ctx.platform(),
                        ctx.profileId(),
                        wrongPin,
                        mutatedProfile,
                        ProfileRegistry.patchMetadata(mutatedProfile),
                        ctx.recipeRoot(),
                        ctx.qgapi(),
                        ctx.vehicle());
        check(
                rejected(() ->
                        validateStep(
                                mutated,
                                "original-navi-vin.json",
                                NativeCore.entries(ctx.qgapi()),
                                new ArrayList<>(),
                                dir.resolveSibling("wrong-pin"))),
                "QGAPI pin mismatch accepted");
        Map<String, Object> vinMetadata = Json.object(ctx.metadata().get("original-navi-vin.json"));
        var badAbi =
                new PatchTarget.Patch(
                        ctx.profile(),
                        30,
                        "x86_64",
                        ctx.tools(),
                        "jar",
                        "original:QGAPI",
                        ctx.qgapi(),
                        dir.resolveSibling("wrong-abi"),
                        dir.resolveSibling("wrong-abi-decoded"),
                        Map.of(),
                        NativeCore.entries(ctx.qgapi()),
                        null,
                        Map.of(),
                        new ArrayList<>(),
                        new LinkedHashMap<>());
        Path vinRoot = Storage.confined(ctx.recipeRoot().getParent(), "common-qinggan-11/patches");
        check(
                rejected(() ->
                        Recipes.validateApi30(
                                "original-navi-vin.json",
                                vinMetadata,
                                new PatchTarget(
                                        badAbi,
                                        vinRoot,
                                        Json.object(vinMetadata.get("constants")),
                                        true))),
                "Wrong OEM recipe ABI accepted");
    }

    // The embedded vehicle guard of a QGAPI-routed profile: the key-43 branch precedes the OEM
    // product fork, and the guard never accepts its own output twice.
    private static void checkNvramPatched(Context ctx, byte[] dex) throws Exception {
        var ins = new ArrayList<org.jf.dexlib2.iface.instruction.Instruction>();

        OriginalNaviVehicleGuard.nvramMethod(
                        OriginalNaviVehicleGuard.classes(dex).get(OriginalNaviVehicleGuard.API))
                .getImplementation()
                .getInstructions()
                .forEach(ins::add);

        check(ins.size() == 22, "nvramRead size differs: " + ins.size());
        check(
                ins.get(0).getOpcode() == org.jf.dexlib2.Opcode.CONST_16
                        && ((org.jf.dexlib2.iface.instruction.NarrowLiteralInstruction) ins.get(0))
                                        .getNarrowLiteral()
                                == 43
                        && ins.get(1).getOpcode() == org.jf.dexlib2.Opcode.IF_NE
                        && ins.get(2).getOpcode() == org.jf.dexlib2.Opcode.INVOKE_STATIC
                        && ((org.jf.dexlib2.iface.instruction.ReferenceInstruction) ins.get(2))
                                .getReference()
                                .toString()
                                .equals(OriginalNaviVehicleGuard.HELPER + "->lookup()I")
                        && ins.get(3).getOpcode() == org.jf.dexlib2.Opcode.MOVE_RESULT
                        && ins.get(4).getOpcode() == org.jf.dexlib2.Opcode.IF_EQZ
                        && ins.get(5).getOpcode() == org.jf.dexlib2.Opcode.INVOKE_STATIC
                        && ins.get(6).getOpcode() == org.jf.dexlib2.Opcode.MOVE_RESULT_OBJECT
                        && ins.get(7).getOpcode() == org.jf.dexlib2.Opcode.RETURN_OBJECT
                        && ins.get(8).getOpcode() == org.jf.dexlib2.Opcode.SGET_OBJECT,
                "nvramRead guard prologue differs");

        try {
            OriginalNaviVehicleGuard.apply(
                    "original:QGAPI",
                    OriginalNaviVehicleGuard.hash(java.nio.file.Files.readAllBytes(ctx.qgapi())),
                    30,
                    "arm64-v8a",
                    ctx.qgapi(),
                    dex);
            throw new AssertionError("patched wrapper accepted again");
        } catch (Failure expected) {
            // The pinned shape check rejects its own output.
        }
    }

    private static void runVehicle(Context ctx, String target, Path work) throws Exception {
        Path dir = work.resolve("vehicle-" + target);

        Files.createDirectories(dir);
        var entries = NativeCore.entries(ctx.vehicle());
        var added = new ArrayList<Path>();
        validateStep(ctx, "original-navi-vehicle.json", entries, added, dir);
        applyStep(ctx, "original-navi-vehicle.json", entries, added, dir);
        check(
                OriginalNaviVehicleGuard.classes(entries.get("classes.dex"))
                        .containsKey(OriginalNaviVehicleGuard.VEHICLE),
                "vehicle owner class missing");
        Set<String> helpers = helperClasses(added);
        check(
                helpers.contains("Lcom/voyemu/qgapi/VehicleBroker;")
                        && !helpers.contains("Lcom/voyemu/qgapi/BrokerVin;"),
                "vehicle helper isolation differs: " + helpers);

        var wrongPin = new HashMap<String, Object>(ctx.data());
        var originalMap = new HashMap<>(Json.obj(wrongPin, "original"));
        var vehicleMap = new HashMap<>(Json.object(originalMap.get("QGVehicle")));
        vehicleMap.put("sha256", "0".repeat(64));
        originalMap.put("QGVehicle", vehicleMap);
        wrongPin.put("original", originalMap);
        var mutatedProfile =
                new ProfileRegistry.Profile(
                        ctx.profileId(),
                        "",
                        wrongPin,
                        "voyemu/profiles/" + ctx.profileId() + "/",
                        ctx.root());
        var mutated =
                new Context(
                        ctx.root(),
                        ctx.platform(),
                        ctx.profileId(),
                        wrongPin,
                        mutatedProfile,
                        ProfileRegistry.patchMetadata(mutatedProfile),
                        ctx.recipeRoot(),
                        ctx.qgapi(),
                        ctx.vehicle());
        check(
                rejected(() ->
                        validateStep(
                                mutated,
                                "original-navi-vehicle.json",
                                NativeCore.entries(ctx.vehicle()),
                                new ArrayList<>(),
                                dir.resolveSibling("wrong-pin"))),
                "QGVehicle pin mismatch accepted");
    }

    public static void main(String[] args) throws Exception {
        check(
                args.length == 5 || args.length == 6,
                "ROOT PLATFORM PROFILE QGAPI_JAR [QGVEHICLE_JAR] WORK required");
        Path root = Path.of(args[0]).toRealPath(),
                platform = Path.of(args[1]).toRealPath(),
                qgapi = Path.of(args[3]).toRealPath(),
                vehicle = args.length == 6 ? Path.of(args[4]).toRealPath() : null,
                work = Path.of(args[args.length - 1]).toAbsolutePath();
        String profileId = args[2];
        Files.createDirectories(work);
        var profileData =
                Json.object(
                        Json.parse(
                                Files.readString(
                                        root.resolve("profiles/" + profileId + "/profile.json"))));
        boolean externalVehicle = Json.obj(profileData, "original").containsKey("QGVehicle");

        for (String target : List.of("arm", "x86")) {
            var ctx = context(root, platform, profileId, target, qgapi, vehicle);
            check(
                    Json.obj(profileData, "original").containsKey("QGVehicle") == (vehicle != null),
                    "profile vehicle declaration and provided JAR differ");
            runQapi(ctx, target, work);

            if (externalVehicle) {
                runVehicle(ctx, target, work);
            }
        }

        System.out.println(
                "PASS Original Navi OEM recipes on real QGAPI audio→VIN and QGVehicle for "
                        + profileId
                        + " on both resolved targets");
    }
}

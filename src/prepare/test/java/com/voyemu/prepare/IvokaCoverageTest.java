package com.voyemu.prepare;

import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Classify the whole Qinggan inventory independently of the presence of the patch. */
public final class IvokaCoverageTest {
    private static final String BOOT = "api30-ivoka-boot.json";
    private static final String NONE = "absent";
    private static final Map<String, String> CONTRACTS =
            Map.of(
                    "free-09-chinese-20221230-nxp-rc45", "qgapi-use-libraries.json",
                    "free-09-chinese-20260106-6.0.3", "ivoka-silent-foreground.json",
                    "free-11-chinese-20250710-6.11.1", "api30-framework-libraries.json",
                    "free-11-chinese-20260731-7.3.1", "framework-libraries.json",
                    "free-11-russian-20250510-rc7.1", NONE,
                    "free-11-russian-20251113-rc13.1", NONE,
                    "free-11-russian-20260318-rc1", NONE);

    public static void main(String[] args) throws Exception {
        Map<String, Map<String, String>> expected = new TreeMap<>(), actual = new TreeMap<>();

        CONTRACTS.forEach((id, contract) ->
                expected.put(
                        id,
                        id.startsWith("free-09-")
                                ? Map.of("arm", "arm64-v8a")
                                : Map.of("arm", "arm64-v8a", "x86", "x86_64")));

        for (var profile : new ProfileRegistry(Path.of(args[0])).list()) {
            if (!profile.platform().startsWith("qinggan")) {
                continue;
            }

            var data = profile.data();
            var targets = targets(data);
            actual.put(profile.id(), targets);
            String contract = CONTRACTS.get(profile.id());

            if (contract == null) {
                throw new AssertionError("Unclassified profile: " + profile.id());
            }

            Artifacts.requireIvokaInstall(data);
            var patches = Json.obj(data, "patches");
            var originals = Json.obj(data, "original");
            var installs = Json.list(data.get("install"));
            var ivoka =
                    installs.stream()
                            .map(Json::object)
                            .filter(i -> "patched:Ivoka".equals(i.get("artifact")))
                            .toList();

            if (NONE.equals(contract)) {
                if (originals.containsKey("Ivoka")
                        || patches.containsKey("Ivoka")
                        || !ivoka.isEmpty()) {
                    throw new AssertionError(profile.id());
                }
            } else {
                var patch = Json.obj(patches, "Ivoka");
                var steps = Json.list(patch.get("steps"));

                if (!originals.containsKey("Ivoka")
                        || ivoka.size() != 1
                        || !"original:Ivoka".equals(patch.get("input"))) {
                    throw new AssertionError(profile.id());
                }

                if (profile.platform().equals("qinggan09")) {
                    if (!steps.getLast().equals(contract)
                            || steps.contains("ivoka-silent-foreground.json")
                                    != contract.equals("ivoka-silent-foreground.json")) {
                        throw new AssertionError(profile.id());
                    }
                } else {
                    if (!steps.equals(List.of(contract, BOOT))) {
                        throw new AssertionError(profile.id());
                    }

                    var metadata = Json.object(ProfileRegistry.patchMetadata(profile).get(BOOT));
                    var pin = Json.str(Json.obj(originals, "Ivoka"), "sha256");

                    if (!Json.obj(metadata, "constants")
                                    .equals(Map.of("original_sha256_allowlist", List.of(pin)))
                            || !List.of(Map.of("operation", "guardIvokaBoot", "args", List.of()))
                                    .equals(metadata.get("calls"))) {
                        throw new AssertionError(profile.id());
                    }

                    mutations(data, contract, ivoka.getFirst());
                }
            }

            var foreign = Json.obj(data, "patches");
            foreign.put("Other", Map.of("input", "original:Other", "steps", List.of(BOOT)));
            reject(data, "patches", foreign);
        }

        if (!actual.equals(expected)) {
            throw new AssertionError("Unclassified Qinggan target: " + actual);
        }
    }

    private static Map<String, String> targets(Map<String, Object> data) {
        var targets = new TreeMap<String, String>();

        if (data.containsKey("targets")) {
            Json.obj(data, "targets")
                    .forEach((key, value) ->
                            targets.put(key, Json.str(Json.object(value), "guestAbi")));
        } else {
            var image = Json.str(Json.obj(data, "android"), "package");
            targets.put("arm", image.substring(image.lastIndexOf(';') + 1));
        }

        return targets;
    }

    private static void mutations(
            Map<String, Object> data, String library, Map<String, Object> install) {
        for (var steps :
                List.of(
                        List.of(library),
                        List.of(library, BOOT, BOOT),
                        List.of(BOOT, library),
                        List.of(BOOT))) {
            var patches = Json.obj(data, "patches");
            var patch = Json.obj(patches, "Ivoka");
            patch.put("steps", steps);
            patches.put("Ivoka", patch);
            reject(data, "patches", patches);
        }

        var patches = Json.obj(data, "patches");
        var wrong = Json.obj(patches, "Ivoka");
        wrong.put("input", "original:Other");
        patches.put("Ivoka", wrong);
        reject(data, "patches", patches);
        patches = Json.obj(data, "patches");
        patches.put("Alias", Map.of("input", "original:Ivoka", "steps", List.of()));
        reject(data, "patches", patches);
        patches = Json.obj(data, "patches");
        patches.remove("Ivoka");
        reject(data, "patches", patches);
        var originals = Json.obj(data, "original");
        originals.put("Alias", originals.remove("Ivoka"));
        reject(data, "original", originals);
        var installs = Json.list(data.get("install"));
        installs.remove(install);
        reject(data, "install", installs);
        installs.add(Map.of("type", "apk", "artifact", "original:Ivoka"));
        reject(data, "install", installs);
        installs.add(install);
        reject(data, "install", installs);
        installs.set(installs.size() - 2, install);
        reject(data, "install", installs);
    }

    private static void reject(Map<String, Object> data, String key, Object value) {
        var changed = new TreeMap<>(data);

        changed.put(key, value);

        try {
            Artifacts.requireIvokaInstall(changed);
            throw new AssertionError("Accepted invalid Ivoka " + key);
        } catch (Failure expected) {
            if (!expected.code.equals("PATCH_SOURCE")) {
                throw expected;
            }
        }
    }
}

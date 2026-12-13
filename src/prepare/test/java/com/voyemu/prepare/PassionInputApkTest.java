package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Run the declared recipe on the imported APK with the profile's two external libraries. */
public final class PassionInputApkTest {
    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]), original = Path.of(args[1]);
        String name = PassionInputMethodGuard.NAME;
        String id = TestProfiles.declaring(root, name);
        Path dir = root.resolve("profiles").resolve(id);
        var data = Json.object(Json.parse(Files.readString(dir.resolve("profile.json"))));
        var profile = new ProfileRegistry.Profile(id, "test", data, "");
        var patch = Json.obj(Json.obj(data, "patches"), "VoyahInputMethod");
        var steps = List.of("framework-libraries.json", name + ".json");

        if (!Json.list(patch.get("steps")).equals(steps)) {
            throw new AssertionError("Expected the input method recipe");
        }

        var inputs = new HashMap<String, Path>();

        for (Object use : Json.list(patch.get("uses"))) {
            String key = (String) use;
            var input = Json.obj(Json.obj(data, "original"), key.substring("original:".length()));
            inputs.put(key, original.resolveSibling(Json.str(input, "file")));
        }

        for (String abi : List.of("arm64-v8a", "x86_64")) {
            Map<String, byte[]> entries = new TreeMap<>(NativeCore.entries(original));
            var state =
                    new PatchTarget.Patch(
                            profile,
                            30,
                            abi,
                            null,
                            "apk",
                            Json.str(patch, "input"),
                            original,
                            null,
                            null,
                            inputs,
                            entries,
                            null,
                            Map.of(),
                            new ArrayList<>(),
                            Map.of());
            int size = entries.size();
            byte[] manifest = entries.get("AndroidManifest.xml");
            byte[] dex = entries.get("classes.dex");

            for (String step : steps) {
                Path recipe = dir.resolve("patches").resolve(step);
                var metadata = Json.object(Json.parse(Files.readString(recipe)));
                metadata.put("sourceSha256", FilesSupport.hash(recipe));
                var target =
                        new PatchTarget(
                                state, recipe.getParent(), Json.obj(metadata, "constants"), false);
                Recipes.validateApi30(step, metadata, target);
                Recipes.apply(step, metadata, target);
            }

            var libraries =
                    List.of(
                            "android.car",
                            "voyemu.platform.callbacks",
                            "voyemu.window",
                            "voyemu.mega");

            if (!Arrays.equals(entries.get("classes.dex"), dex)
                    || !Arrays.equals(
                            entries.get("AndroidManifest.xml"),
                            ManifestLibraries.add(manifest, libraries))) {
                throw new AssertionError("Missing framework libraries or altered keyboard DEX");
            }

            if (entries.size() != size + 2
                    || !Arrays.equals(
                            entries.get("lib/armeabi-v7a/libjni_pinyinime.so"),
                            Files.readAllBytes(inputs.get("original:PinyinDecoder")))
                    || !Arrays.equals(
                            entries.get("lib/armeabi-v7a/libdwEngineHw.so"),
                            Files.readAllBytes(inputs.get("original:HandwritingEngine")))) {
                throw new AssertionError("ARM32 libraries missing from the prepared input method");
            }
        }
    }
}

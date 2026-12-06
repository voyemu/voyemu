package com.voyemu.prepare;

import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public final class NativeFilesTest {
    private static final String FREE_611 = "free-11-chinese-20250710-6.11.1";
    private static final String FREE_RC1 = "free-11-russian-20260318-rc1";

    private static void require(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static ProfileRegistry.Profile qinggan11(String id, Map<String, Object> patches) {
        return new ProfileRegistry.Profile(
                id, id, Map.of("platform", "qinggan11", "board", "8155", "patches", patches), "");
    }

    public static void main(String[] args) throws Exception {
        var graph611 = Api30NativeFiles.forProfile(qinggan11(FREE_611, Map.of()));

        // The car SELinux files stay unchanged; the graph only exposes libqg_runtime.so.
        require(
                graph611.stream()
                        .map(Api30NativeFiles.Spec::id)
                        .toList()
                        .equals(List.of("public-qg-runtime-api30")),
                "Exact Free native graph required");
        require(
                graph611.get(0).target().equals("/system/etc/public.libraries.txt")
                        && graph611.get(0)
                                .outputPin()
                                .equals(
                                        "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763"),
                "Public library output must match the native producer");
        require(
                Api30NativeFiles.forProfile(qinggan11(FREE_RC1, Map.of())).equals(graph611),
                "RC1 must select the common graph");
        var featured =
                new ProfileRegistry.Profile(
                        TestProfiles.SYNTHETIC,
                        "test",
                        Map.of(
                                "platform",
                                "qinggan11",
                                "board",
                                "8155",
                                "features",
                                Map.of(
                                        "original_navi",
                                        true,
                                        "ui_observer_required",
                                        true,
                                        "ui_observer_root_accessibility",
                                        true),
                                "patches",
                                Map.of()),
                        "");
        require(
                Api30NativeFiles.forProfile(featured).equals(graph611),
                "Original Navi and the rooted observer must not change the native graph");
        boolean denied;

        for (int count : List.of(0, 2)) {
            var patches = new LinkedHashMap<String, Object>();

            for (int i = 0; i < count; ++i) {
                patches.put(
                        i == 0 ? graph611.get(0).id() : "original-navi-selinux",
                        Map.of("type", "file"));
            }

            var data =
                    Map.<String, Object>of(
                            "patches", patches, "platform", "qinggan11", "board", "8155");
            var profile = new ProfileRegistry.Profile(TestProfiles.SYNTHETIC, "test", data, "");
            denied = false;

            try {
                PreparationMain.nativeFileOutputs(
                        Map.of(), profile, Map.of(), Map.of(), (path, pin) -> path);
            } catch (Failure expected) {
                denied = "PREPARATION_NATIVE_FILE".equals(expected.code);
            }

            require(denied, "qinggan11 accepted a native graph of size " + count);
        }

        // Other platforms install the car SELinux files unchanged and have no native file node.
        require(
                Api30NativeFiles.forPlatform("qinggan09").isEmpty()
                        && Api30NativeFiles.forPlatform("passion").isEmpty(),
                "Another platform selected a native file graph");
        System.out.println("qinggan11 native graph and negative selection checks passed");
    }
}

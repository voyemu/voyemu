package com.voyemu.prepare;

import java.util.List;

/** Exact native outputs accepted from the registered API30 clean base; no file transforms. */
final class Api30NativeFiles {
    record Spec(String id, String target, String inputPin, String outputPin) {
        String step() {
            return id + ".json";
        }
    }

    /** The qinggan11 graph keeps the car SELinux files and only exposes libqg_runtime.so. */
    static final List<Spec> QINGGAN11_SPECS =
            List.of(
                    new Spec(
                            "public-qg-runtime-api30",
                            "/system/etc/public.libraries.txt",
                            "34c43bf7099fc57daf2db5de07891eb20f76eafa6d9d8a4f4f01e0cefb48c070",
                            "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763"));

    /**
     * The native graph of a profile platform, mirrored with api30_file_recipes_for. Other platforms
     * install the car files unchanged and have no node.
     */
    static List<Spec> forPlatform(Object platform) {
        if ("qinggan11".equals(platform)) {
            return QINGGAN11_SPECS;
        }

        return List.of();
    }

    static List<Spec> forProfile(ProfileRegistry.Profile profile) {
        return forPlatform(profile.data().get("platform"));
    }

    private Api30NativeFiles() {}
}

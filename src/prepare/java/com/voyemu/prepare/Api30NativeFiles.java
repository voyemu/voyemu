package com.voyemu.prepare;

import java.util.List;

/** Exact native outputs accepted from the registered API30 clean base; no file transforms. */
final class Api30NativeFiles {
    record Spec(String id, String target, String inputPin, String outputPin) {
        String step() {
            return id + ".json";
        }
    }

    static final List<Spec> SPECS =
            List.of(
                    new Spec(
                            "selinux-services-api30",
                            "/system/etc/selinux/plat_sepolicy.cil",
                            "f6d5316e443b6830d5331e6586cc0fc1df2ea8a59853ae3b0870945990145a17",
                            "ff445a22bb8718bed947ca97f05d091d0e62a87bb309165cc2c67945e7bd2d14"),
                    new Spec(
                            "selinux-service-contexts-api30",
                            "/system/etc/selinux/plat_service_contexts",
                            "e4a9f3406dc9c3ff5a03c4b478941e02bede17ee95798bdbce1a31cc33f40959",
                            "ac366650a5d9e011d299845155d1319a1f35ec92e107cc1cded0973fa945f1b5"),
                    new Spec(
                            "selinux-hash-api30",
                            "/system/etc/selinux/plat_sepolicy_and_mapping.sha256",
                            "391829e0167f44415e54ba64692ad410b1398b16263869beb22e427130eae766",
                            "99c1b908750a0a1320e160aa9b20dc0129c332e5667dbdb3c29f33982a55561a"));

    /** The qinggan11 graph keeps the car SELinux files and only exposes libqg_runtime.so. */
    static final List<Spec> QINGGAN11_SPECS =
            List.of(
                    new Spec(
                            "public-qg-runtime-api30",
                            "/system/etc/public.libraries.txt",
                            "34c43bf7099fc57daf2db5de07891eb20f76eafa6d9d8a4f4f01e0cefb48c070",
                            "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763"));

    /** The native graph of a profile platform, mirrored with api30_file_recipes_for. */
    static List<Spec> forPlatform(Object platform) {
        if ("qinggan11".equals(platform)) {
            return QINGGAN11_SPECS;
        }

        return SPECS;
    }

    static List<Spec> forProfile(ProfileRegistry.Profile profile) {
        return forPlatform(profile.data().get("platform"));
    }

    static final String MAPPING = "/system/etc/selinux/mapping/30.0.cil",
            MAPPING_PIN = "c14ab911584595a94e6783600371fed23cec1d56b8001383584a3192d028eb60";

    private Api30NativeFiles() {}
}

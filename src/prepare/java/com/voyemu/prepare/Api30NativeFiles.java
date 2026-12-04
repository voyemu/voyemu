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

    static final List<Spec> PASSION_SPECS =
            List.of(
                    new Spec(
                            "passion-services",
                            "/system/etc/selinux/plat_sepolicy.cil",
                            "f6d5316e443b6830d5331e6586cc0fc1df2ea8a59853ae3b0870945990145a17",
                            "538c1d01b76918f891eb48f7e1d901f9227276ed2ab4711212844337294fe0e9"),
                    new Spec(
                            "passion-service-contexts",
                            "/system/etc/selinux/plat_service_contexts",
                            "e4a9f3406dc9c3ff5a03c4b478941e02bede17ee95798bdbce1a31cc33f40959",
                            "25c66b18abdb1bf102f5012387d54336c12a67c80e4ab540b90fdb863c1b82b6"),
                    new Spec(
                            "passion-property-contexts",
                            "/system/etc/selinux/plat_property_contexts",
                            "a49213f01ea1f8ec19b41311116bc9324c682af1482297e4bbbc05265dfd623e",
                            "1f322fc1fdea910bee266cc00126d2e8429b82a4a283250f12655e5d49b83d2c"),
                    new Spec(
                            "passion-hwservice-contexts",
                            "/system/etc/selinux/plat_hwservice_contexts",
                            "8b4e2ffcb1a9f8e56423961a561534dd56f9f6b35d26fc0be2b8492e86797c2e",
                            "2b2ebe82d3b754dc9a00d50de124d7c07ca7c847db91e918d8e1e08778d7ce19"),
                    new Spec(
                            "passion-file-contexts",
                            "/system/etc/selinux/plat_file_contexts",
                            "cf0a4db0a9962781c83e6d1430c23276ebd406c404a54ab2226a1dfa4ac2844c",
                            "7666f90b4e59f6744335d9ea7fccfabf512a70d0911aef9d56533f13c876811e"),
                    new Spec(
                            "passion-policy-hash",
                            "/system/etc/selinux/plat_sepolicy_and_mapping.sha256",
                            "391829e0167f44415e54ba64692ad410b1398b16263869beb22e427130eae766",
                            "aa150c95b8e4f51d3c648273f1eb36d42d2aad9f7f3860e09648633484550bda"));

    /** The native graph of a profile platform, mirrored with api30_file_recipes_for. */
    static List<Spec> forPlatform(Object platform) {
        if ("qinggan11".equals(platform)) {
            return QINGGAN11_SPECS;
        }

        return "passion".equals(platform) ? PASSION_SPECS : SPECS;
    }

    static List<Spec> forProfile(ProfileRegistry.Profile profile) {
        return forPlatform(profile.data().get("platform"));
    }

    static final String MAPPING = "/system/etc/selinux/mapping/30.0.cil",
            MAPPING_PIN = "c14ab911584595a94e6783600371fed23cec1d56b8001383584a3192d028eb60";

    private Api30NativeFiles() {}
}

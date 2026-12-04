package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

/** Checks the NXP profile services and its exported recipes against the production handlers. */
public final class NxpProfileDefinitionTest {
    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]);
        String id = TestProfiles.declaring(root, "nxp-music-media-compat");
        var definition =
                Json.object(
                        Json.parse(
                                Files.readString(
                                        root.resolve("profiles/" + id + "/profile.json"))));
        var profile =
                new ProfileRegistry.Profile(
                        id, "source", definition, "voyemu/profiles/" + id + "/", root);

        checkProfileDefinition(definition, profile);
        System.out.println("PASS NXP profile services and exported recipe dispatch");
    }

    static void checkProfileDefinition(
            Map<String, Object> definition, ProfileRegistry.Profile profile) throws Exception {
        var config = Json.obj(definition, "configure");

        check(
                !config.containsKey("services")
                        && Json.list(config.get("start"))
                                .equals(
                                        List.of(
                                                "com.qinggan.canbus.service/.RegistrationService",
                                                Map.of(
                                                        "component",
                                                        "com.voyemu.oem/.RegistrationService",
                                                        "mode",
                                                        "service"),
                                                Map.of(
                                                        "component",
                                                        "com.qinggan.sttservice/com.qinggan.speech.vui.VuiService",
                                                        "mode",
                                                        "service"))),
                "Factory must start both actual Binder services before the real OEM Voice service"
                        + " using the production configure.start schema");
        check(
                Json.list(Json.obj(definition, "verify").get("services"))
                        .equals(List.of("qg.canbus", "qg.key_manager", "qg.system_policy")),
                "Factory Binder readiness must require CAN, key manager and the proven SystemPolicy"
                        + " service");
        var exported = ProfileRegistry.patchMetadata(profile);

        for (String name :
                List.of("nxp-music-media-compat.json", "nxp-launcher-display-routing.json")) {
            check(exported.containsKey(name), "Production profile must declare " + name);
            check(
                    Recipes.hasRegisteredCoverage(name, Json.object(exported.get(name))),
                    "Canonical exported recipe must match production handler pin: " + name);
        }

        // The car SELinux files are installed unchanged, so no SELinux recipe is exported.
        for (String name : exported.keySet()) {
            check(!name.startsWith("selinux-"), "Unexpected SELinux recipe " + name);
        }
    }
}

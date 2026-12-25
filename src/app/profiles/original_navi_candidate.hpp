#pragma once
#include "check.hpp"
#include "model.hpp"
#include "profile_catalog.hpp"
#include <algorithm>
#include <array>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
namespace voyemu {
inline constexpr std::string_view original_navi_cert =
        "b2e962ed163aed0831d6d08ee41ca9406ae970032aa4df8a4c3b41d222b201d3";
inline constexpr std::string_view original_navi_target =
        "/system/priv-app/dueros/Dueros-h97c-signed.apk";

inline void original_navi_need(bool ok) {
    if (!ok) {
        throw VoyemuError("QINGGAN11_ORIGINAL_NAVI", "candidate contract differs");
    }
}

// The stock navigation app of the firmware is installed when the profile declares the
// original_navi feature; its recipes and graph are details of that feature.
inline bool original_navi_requested(const Json &definition) {
    const auto features = definition.value("features", Json::object());

    return features.is_object() && features.value("original_navi", Json(false)) == true;
}

inline bool free731_usb_test_volume_visibility(const Json &definition) {
    const bool enabled = profile_feature(definition, "usb_test_volume_visibility");

    original_navi_need(!enabled ||
                       (profile_scope(definition) ==
                                ProfileScope{ProfilePlatform::qinggan11, ProfileBoard::sa8155} &&
                        original_navi_requested(definition)));

    return enabled;
}

inline constexpr auto original_navi_egl =
        "voyemu/profiles/common-qinggan-11/patches/original-navi-egl.json";

inline bool original_navi_external_vehicle(const Json &definition) {
    return definition.at("original").contains("QGVehicle");
}

inline std::string original_navi_services_input(const Json &definition) {
    return original_navi_external_vehicle(definition) ? "patched:api30-secondary-navigation"
                                                      : "android:/system/framework/services.jar";
}

inline Json original_navi_services_steps(const Json &definition) {
    auto steps = Json::array(
            {original_navi_external_vehicle(definition)
                     ? "voyemu/profiles/common-qinggan-11/patches/original-navi-libraries.json"
                     : "voyemu/profiles/common-qinggan-11/patches/original-navi-sdk-libraries.json"});

    if (free731_usb_test_volume_visibility(definition)) {
        steps.push_back("usb-mount-visibility.json");
    }

    return steps;
}

inline Json original_navi_qgapi_steps(const Json &definition) {
    auto steps = Json::array({"api30-audio-consumer.json", "original-navi-vin.json"});

    // The vehicle guard rides the QGVehicle JAR when the firmware ships one; a firmware that
    // keeps the car type reader in its own Navi APK needs the same broker from the QGAPI JAR.
    if (!original_navi_external_vehicle(definition)) {
        steps.push_back("original-navi-vehicle.json");
    }

    if (free731_usb_test_volume_visibility(definition)) {
        steps.push_back("usb-port-metadata.json");
    }

    return steps;
}

// The authoring definition may be renamed, but its OEM set must come from one bundled recipe.
inline void original_navi_pins(const Json &definition) {
    const auto &original = definition.at("original");
    const bool vehicle = original_navi_external_vehicle(definition);
    const bool usb = free731_usb_test_volume_visibility(definition);

    for (const auto &record : embedded_profile_catalog()) {
        const auto &trusted = record.at("definition");

        if (!original_navi_requested(trusted) ||
            vehicle != original_navi_external_vehicle(trusted) ||
            usb != free731_usb_test_volume_visibility(trusted)) {
            continue;
        }

        const auto &pins = trusted.at("original");

        if (original.at("Navi") == pins.at("Navi") && original.at("QGAPI") == pins.at("QGAPI") &&
            original.at("QGMOD") == pins.at("QGMOD") &&
            (!vehicle || original.at("QGVehicle") == pins.at("QGVehicle")) &&
            definition.at("acquisition").at("images").at("system") ==
                    trusted.at("acquisition").at("images").at("system")) {
            return;
        }
    }

    original_navi_need(false);
}

inline Json original_navi_marker(const Json &definition) {
    const auto &original = definition.at("original").at("Navi");

    return {{"schema", 1},
            {"artifact", "original:Navi"},
            {"package", "com.baidu.naviauto"},
            {"target", std::string(original_navi_target)},
            {"sha256", original.at("sha256")},
            {"certificate_sha256", std::string(original_navi_cert)},
            {"historical_source_image_sha256",
             definition.at("acquisition").at("images").at("system").at("sha256")}};
}

inline std::map<std::string, std::string> original_navi_preflight(const Json &definition, int api) {
    const auto need = original_navi_need;

    need(original_navi_requested(definition) && api == 30 &&
         profile_scope(definition) ==
                 ProfileScope{ProfilePlatform::qinggan11, ProfileBoard::sa8155});
    original_navi_pins(definition);
    const bool vehicle = original_navi_external_vehicle(definition);
    const auto &patches = definition.at("patches");
    need(patches.contains("api30-secondary-navigation") == vehicle && !patches.contains("Navi"));

    if (vehicle) {
        need(patches.at("api30-secondary-navigation") ==
             Json{{"type", "jar"},
                  {"input", "android:/system/framework/services.jar"},
                  {"steps", Json::array({"api30-secondary-navigation.json"})}});
    }

    const auto &original = definition.at("original").at("Navi");
    need(original.at("source").at("package") == "com.baidu.naviauto" &&
         original.at("acquisition") ==
                 Json{{"image", "system"}, {"path", std::string(original_navi_target)}});
    unsigned count = 0;

    for (const auto &i : definition.at("install")) {
        const auto artifact = i.value("artifact", std::string{}),
                   pkg = i.value("package", std::string{});

        if (artifact == "original:Navi") {
            need(i.at("type") == "apk" && i.at("target") == original_navi_target &&
                 pkg == "com.baidu.naviauto");
            ++count;
        } else {
            need(artifact != "patched:Navi" && pkg != "com.baidu.naviauto" &&
                 i.value("target", Json()) != original_navi_target &&
                 artifact != "component:view-observation" &&
                 artifact != "patched:api30-secondary-navigation" &&
                 (vehicle || i.value("target", Json()) != "/system/framework/QGVehicle.jar"));
        }
    }

    need(count == 1);
    const auto &permissions = definition.at("compatibility").at("privapp_whitelist");
    need(permissions.at("file") == "files/voyemu-privapp.xml" &&
         permissions.at("packages").at("com.baidu.naviauto") ==
                 Json::array({"android.permission.READ_LOGS",
                              "android.permission.MOUNT_UNMOUNT_FILESYSTEMS",
                              "android.permission.INTERACT_ACROSS_USERS",
                              "android.permission.WRITE_MEDIA_STORAGE"}));
    need(definition.at("files").at("launcher-privapp") == Json({{"file", "voyemu-privapp.xml"}}));
    unsigned permission_installs = 0;

    for (const auto &i : definition.at("install")) {
        if (i.value("artifact", std::string{}) == "files:launcher-privapp") {
            need(i == Json({{"artifact", "files:launcher-privapp"},
                            {"type", "file"},
                            {"target", "/system/etc/permissions/voyemu-privapp.xml"},
                            {"mode", "0644"}}));
            ++permission_installs;
        }
    }

    need(permission_installs == 1);
    need(definition.at("components").at("canbus") == "components/canbus");
    unsigned provider_installs = 0;

    for (const auto &i : definition.at("install")) {
        if (i.value("artifact", std::string{}) == "component:canbus") {
            need(i.at("type") == "apk" &&
                 i.at("target") == "/system/priv-app/VoyemuCanBus/VoyemuCanBus.apk" &&
                 i.at("package") == "com.qinggan.canbus.service");
            ++provider_installs;
        }
    }

    need(provider_installs == 1);
    // The car platform SELinux files, installed unchanged, give Navi its platform seinfo.
    unsigned mac_installs = 0;

    for (const auto &i : definition.at("install")) {
        if (i.value("target", std::string{}) == "/system/etc/selinux") {
            need(i == Json({{"artifact", "original:PlatSelinux"},
                            {"type", "tree"},
                            {"target", "/system/etc/selinux"}}));
            ++mac_installs;
        }
    }

    need(mac_installs == 1);
    std::map<std::string, std::string> installs;
    std::vector<std::tuple<std::string, Json, std::string>> graph = {
            {"component:view-observation", Json::array({original_navi_egl}),
             "/system/framework/framework.jar"},
            {original_navi_services_input(definition), original_navi_services_steps(definition),
             "/system/framework/services.jar"},
            {"original:QGAPI", original_navi_qgapi_steps(definition),
             "/system/framework/QGAPI.jar"}};

    if (vehicle) {
        graph.emplace_back("original:QGVehicle", Json::array({"original-navi-vehicle.json"}),
                           "/system/framework/QGVehicle.jar");
    }

    for (const auto &[input, steps, target] : graph) {
        std::string key;

        for (auto p = definition.at("patches").begin(); p != definition.at("patches").end(); ++p) {
            const auto source = p.value().value("input", std::string{});
            need(vehicle || source != "original:QGVehicle");

            if (source == input) {
                need(p.value() == Json{{"type", "jar"}, {"input", input}, {"steps", steps}});
                need(key.empty());
                key = p.key();
            }
        }

        need(!key.empty());
        unsigned n = 0;

        for (const auto &i : definition.at("install")) {
            if (i.value("artifact", std::string{}) == "patched:" + key ||
                i.value("target", Json()) == target) {
                need(i.at("artifact") == "patched:" + key);
                need(i.at("type") == "file" && i.at("target") == target &&
                     i.value("mode", std::string("0644")) == "0644");
                ++n;
            }
        }

        need(n == 1);
        installs.emplace("patched:" + key, target);
    }

    return installs;
}

inline std::vector<std::string> original_navi_storage_set(const Json &definition, int api) {
    if (!original_navi_requested(definition)) {
        return {};
    }

    original_navi_preflight(definition, api);

    return {"cmd", "appops", "set", "com.baidu.naviauto", "NO_ISOLATED_STORAGE", "allow"};
}

inline bool original_navi_storage_allowed(std::string_view reply) {
    return std::regex_match(std::string(reply),
                            std::regex(R"(NO_ISOLATED_STORAGE: allow(?:;[^\r\n]*)?)"));
}

inline std::string original_navi_process_context(const std::string &output,
                                                 const std::string &pid) {
    if (!std::regex_match(pid, std::regex("[1-9][0-9]{0,9}"))) {
        return {};
    }

    const std::regex row(
            "(?:[ \t]*LABEL[ \t]+PID[ \t]+NAME[ \t]*\r?\n)?[ \t]*(u:r:platform_app:s0(?::[a-zA-Z0-9_,]+)?)[ \t]+" +
            pid + "[ \t]+com\\.baidu\\.naviauto[ \t]*\r?\n?");
    std::smatch match;

    return std::regex_match(output, match, row) ? match[1].str() : std::string{};
}

inline constexpr std::string_view navi_lib_root = "/system/priv-app/dueros/lib";
using NaviLibraries = std::map<std::string, std::string>;
NaviLibraries original_navi_libraries(const Json &artifact, std::string_view guest,
                                      const Json *bridge);

inline void verify_navi_libraries(const Json &candidate, const NaviLibraries &libraries,
                                  const Json *bridge) {
    const std::string root(navi_lib_root);
    const std::string native = "native:original:Navi";
    const auto need = original_navi_need;

    need(!libraries.empty());
    auto missing = libraries;
    std::map<std::string, std::string> checks;

    for (const auto &[path, pin] : libraries) {
        checks["artifact:" + native + ":" + path] = pin;
        checks["mode:" + path] = "644";
        checks["navi-file:" + path] = "644 0:0 u:object_r:system_file:s0";
        checks["navi-directory:" + std::filesystem::path(path).parent_path().generic_string()] =
                "755 0:0 u:object_r:system_file:s0";
    }

    checks["navi-directory:" + root] = "755 0:0 u:object_r:system_file:s0";
    // Reconstruct the cold evidence from the same pinned descriptor as ABI selection.
    std::map<std::string, std::string> properties;

    if (bridge) {
        checks["native-bridge-files"] = "pinned";

        for (const auto &[path, file] : bridge->at("propertyFiles").items()) {
            const auto pin = file.at("outputSha256").get<std::string>();
            properties.emplace(path, pin);
            checks["artifact:native-bridge:" + path] = pin;

            for (const auto &[key, value] : file.at("values").items()) {
                need(checks.emplace("native-bridge-property:" + key, value.get<std::string>())
                             .second);
            }
        }
    }

    for (const auto &item : candidate.at("installed")) {
        const auto path = item.at("target").get<std::string>();

        if (item.at("artifact") == "native-bridge" ||
            (bridge && bridge->at("propertyFiles").contains(path))) {
            const auto mode = item.at("mode").get<std::string>();
            need(item.at("artifact") == "native-bridge" && properties.contains(path) &&
                 item.at("sha256") == properties.at(path) && item.at("package") == "" &&
                 item.at("mutable") == false && std::regex_match(mode, std::regex("0[0-7]{3}")));
            checks["mode:" + path] = mode.substr(1);
            properties.erase(path);
        }

        if (item.at("artifact") == native || path == root || path.starts_with(root + "/")) {
            need(item.at("artifact") == native && missing.contains(path) &&
                 item.at("sha256") == missing.at(path) && item.at("mode") == "0644" &&
                 item.at("package") == "" && item.at("mutable") == false);
            missing.erase(path);
        }
    }

    need(missing.empty() && properties.empty());

    for (const auto &row : candidate.at("checks")) {
        const auto id = row.value("id", std::string{});

        if (id.starts_with("native-bridge-") || id.starts_with("artifact:native-bridge:") ||
            (bridge && id.starts_with("mode:") &&
             bridge->at("propertyFiles").contains(id.substr(5))) ||
            id.starts_with("artifact:" + native) || id.starts_with("navi-directory:") ||
            id.starts_with("navi-file:") || id.find(":" + root) != std::string::npos) {
            need(checks.contains(id) && row.at("passed") == true &&
                 row.at("actual") == checks.at(id) && row.at("expected") == checks.at(id));
            checks.erase(id);
        }
    }

    need(checks.empty());
}

inline void original_navi_candidate(const Json &definition, int api, const Json &candidate,
                                    const Json &artifacts, const std::string &verified_cert,
                                    const NaviLibraries &libraries, const Json *bridge) {
    const auto need = original_navi_need;

    need(original_navi_requested(definition));
    const auto graph = original_navi_preflight(definition, api);
    const bool deliver_camera = profile_feature(definition, "package_delivery");
    need(!candidate.contains("prepared_packages") && candidate.contains("original_navi_system") &&
         candidate.contains("camera_package") == deliver_camera);

    if (deliver_camera) {
        const auto &camera = candidate.at("camera_package");
        need(camera.is_object() && !camera.empty());
    }

    const Json expected = original_navi_marker(definition);
    need(candidate.at("original_navi_system") == expected && verified_cert == original_navi_cert);
    const auto &original = definition.at("original").at("Navi");
    const auto original_navi_sha = original.at("sha256").get<std::string>();
    const auto &original_artifact = artifacts.at("original:Navi");
    need(original_artifact.at("sha256") == original_navi_sha &&
         original_artifact.at("bytes") == original.at("bytes"));

    for (const auto &[artifact, target] : graph) {
        const auto pin = artifacts.at(artifact).at("sha256").get<std::string>();
        need(sha256_text(pin));
        unsigned rows = 0;

        for (const auto &row : candidate.at("installed")) {
            if (row.value("artifact", std::string{}) == artifact ||
                row.value("target", Json()) == target) {
                need(row.at("artifact") == artifact);
                need(row.at("target") == target && row.at("sha256") == pin &&
                     row.at("mode") == "0644" && row.at("mutable") == false);
                ++rows;
            }
        }

        need(rows == 1);
    }

    const auto &canbus = artifacts.at("component:canbus");
    const auto canbus_pin = canbus.at("sha256").get<std::string>();
    need(sha256_text(canbus_pin));
    need(definition.at("components").at("canbus") == "components/canbus");
    unsigned provider_install = 0;

    for (const auto &i : definition.at("install")) {
        if (i.value("artifact", std::string{}) == "component:canbus") {
            need(i.at("type") == "apk" &&
                 i.at("target") == "/system/priv-app/VoyemuCanBus/VoyemuCanBus.apk" &&
                 i.at("package") == "com.qinggan.canbus.service");
            ++provider_install;
        }
    }

    need(provider_install == 1);
    unsigned provider_row = 0;

    for (const auto &i : candidate.at("installed")) {
        if (i.value("artifact", std::string{}) == "component:canbus") {
            need(i.at("sha256") == canbus_pin &&
                 i.at("target") == "/system/priv-app/VoyemuCanBus/VoyemuCanBus.apk" &&
                 i.at("package") == "com.qinggan.canbus.service" && i.at("mode") == "0644" &&
                 i.at("mutable") == false);
            ++provider_row;
        }
    }

    need(provider_row == 1);
    unsigned authority = 0, provider_privilege = 0;

    for (const auto &c : candidate.at("checks")) {
        const auto id = c.value("id", std::string{});

        if (id == "provider:com.voyemu.free731.identity") {
            need(c.at("passed") == true && c.at("package") == "com.qinggan.canbus.service" &&
                 c.at("class") == "com.qinggan.canbus.service.VinIdentityProvider" &&
                 c.at("artifact_sha256") == canbus_pin);
            ++authority;
        }

        if (id == "privileged-apk:com.qinggan.canbus.service") {
            need(c.at("passed") == true && c.at("privileged") == true &&
                 c.at("updated_system_app") == false &&
                 c.at("effective_apk") == "/system/priv-app/VoyemuCanBus/VoyemuCanBus.apk");
            ++provider_privilege;
        }
    }

    need(authority == 1 && provider_privilege == 1);
    unsigned storage = 0;

    for (const auto &c : candidate.at("checks")) {
        if (c.value("id", std::string{}) == "original-navi-storage-appop") {
            need(c.at("passed") == true && c.at("expected") == "allow" &&
                 original_navi_storage_allowed(c.at("actual").get<std::string>()));
            ++storage;
        }
    }

    need(storage == 1);
    unsigned security = 0;

    for (const auto &c : candidate.at("checks")) {
        if (c.value("id", std::string{}) == "original-navi-security") {
            need(c.at("passed") == true && c.at("package") == "com.baidu.naviauto" &&
                 c.at("transport_rc").is_number_integer() && c.at("transport_rc") == 0 &&
                 c.at("guest_rc").is_number_integer() && c.at("guest_rc") == 0 &&
                 c.at("component") == "com.baidu.naviauto/.NaviAutoActivity" &&
                 c.at("resumed") == true && c.at("policy_seinfo") == "platform" &&
                 c.at("policy_seinfo_source") == "pinned-mac-policy" &&
                 std::regex_match(c.at("process_context").get<std::string>(),
                                  std::regex("u:r:platform_app:s0(?::[a-zA-Z0-9_,]+)?")) &&
                 std::regex_match(c.at("pid").get<std::string>(), std::regex("[1-9][0-9]{0,9}")));
            ++security;
        }
    }

    need(security == 1);
    unsigned installed = 0;

    for (const auto &item : candidate.at("installed")) {
        const auto artifact = item.value("artifact", std::string{}),
                   pkg = item.value("package", std::string{});

        if (artifact == "original:Navi") {
            need(pkg == "com.baidu.naviauto" && item.at("target") == original_navi_target &&
                 item.at("sha256") == original_navi_sha && item.at("mode") == "0644" &&
                 item.at("mutable") == false);
            ++installed;
        } else {
            need(artifact != "patched:Navi" && pkg != "com.baidu.naviauto");
        }
    }

    need(installed == 1);
    verify_navi_libraries(candidate, libraries, bridge);
    unsigned privilege = 0, hash = 0;

    for (const auto &c : candidate.at("checks")) {
        const auto id = c.value("id", std::string{});

        if (id == "privileged-apk:com.baidu.naviauto") {
            need(c.at("passed") == true && c.at("privileged") == true &&
                 c.at("updated_system_app") == false &&
                 c.at("system_base") == original_navi_target &&
                 c.at("effective_apk") == original_navi_target);
            ++privilege;
        }

        if (id == "artifact:original:Navi:" + std::string(original_navi_target)) {
            need(c.at("passed") == true && c.at("expected") == original_navi_sha &&
                 c.at("actual") == original_navi_sha);
            ++hash;
        }
    }

    need(privilege == 1 && hash == 1);
    const std::string target(original_navi_target), parent = "/system/priv-app/dueros";

    for (const auto &[id, value] : std::array<std::pair<std::string, std::string>, 7>{
                 {{"privileged-base:" + target, std::string(original_navi_sha)},
                  {"privileged-owner:" + target, "0:0"},
                  {"privileged-parent-mode:" + parent, "755"},
                  {"privileged-parent-owner:" + parent, "0:0"},
                  {"mode:" + target, "644"},
                  {"privileged-label:" + parent, "u:object_r:system_file:s0"},
                  {"privileged-label:" + target, "u:object_r:system_file:s0"}}}) {
        unsigned count = 0;

        for (const auto &c : candidate.at("checks")) {
            if (c.value("id", std::string{}) == id) {
                need(c.at("passed") == true && c.at("expected") == value &&
                     c.at("actual") == value);
                ++count;
            }
        }

        need(count == 1);
    }
}
} // namespace voyemu

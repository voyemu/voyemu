#include "machine_preparation_internal.hpp"
#include "qinggan11_startup.hpp"
#include "system_base.hpp"
#include <charconv>

namespace voyemu {
using namespace machine_preparation_detail;
namespace {
const std::string &art_diagnostic_script() {
    // Separate bounded streams and the exact child PID survive a nonzero compiler
    // status. No log buffer is cleared and the original compiler argv is untouched.
    static const std::string script =
            R"ART(nonce=$1; parent=$2; shift 2; )ART"
            R"ART(umask 077; )ART"
            R"ART(dir="$parent/voyemu-art-$nonce"; )ART"
            R"ART(mkdir "$dir" || exit 125; )ART"
            R"ART(trap 'rm -f "$dir/stdout" "$dir/stderr"; rmdir "$dir"' EXIT; )ART"
            R"ART(begin=unknown; read begin ignored < /proc/uptime 2>/dev/null || begin=unknown; )ART"
            R"ART("$@" >"$dir/stdout" 2>"$dir/stderr" & )ART"
            R"ART(pid=$!; )ART"
            R"ART(printf 'VOYEMU_ART_BEGIN %s %s %s\n' "$nonce" "$pid" "$begin"; )ART"
            R"ART(wait "$pid"; status=$?; )ART"
            R"ART(end=unknown; read end ignored < /proc/uptime 2>/dev/null || end=unknown; )ART"
            R"ART(printf 'VOYEMU_ART_END %s %s %s %s\n' "$nonce" "$pid" "$end" "$status"; )ART"
            R"ART(printf 'VOYEMU_ART_STDOUT_BEGIN\n'; head -c 65536 "$dir/stdout"; printf '\nVOYEMU_ART_STDOUT_END\n'; )ART"
            R"ART(printf 'VOYEMU_ART_STDERR_BEGIN\n'; head -c 65536 "$dir/stderr"; printf '\nVOYEMU_ART_STDERR_END\n'; )ART"
            R"ART(printf 'VOYEMU_ART_LOGCAT_BEGIN\n'; )ART"
            R"ART(logcat -d -b all --pid="$pid" -v threadtime,monotonic -t 200 2>&1 | head -c 65536; )ART"
            R"ART(printf '\nVOYEMU_ART_LOGCAT_END\n'; )ART"
            R"ART(exit "$status")ART";

    return script;
}

bool passion_platform(const Json &profile) {
    return record_declares(profile, ProfilePlatform::passion, ProfileBoard::sa8155);
}

bool qinggan11_platform(const Json &profile) {
    return record_declares(profile, ProfilePlatform::qinggan11, ProfileBoard::sa8155);
}

// The reviewed qinggan11 source Launchers whose second launcher activity owns the secondary
// display.
bool qinggan11_reviewed_launcher(const Json &profile) {
    const auto &pin = profile.at("original").at("Launcher").at("sha256");

    return pin == "48665cf9d6bb50b49b3aa0b1aa73bdb0ac5d9d7071240c46c7f13d07d4114d7e" ||
           pin == "94007beb0eed82807d3f20429435f2bbd585d9d52e6125b2a40779fc8cd2683c" ||
           pin == "b3287150827e7fa51072bcbcba257539101cda8433c5f9d3a95f4ca905abd567";
}
} // namespace

Json android_candidate_ui_request(int timeout_ms) {
    need(timeout_ms >= 1 && timeout_ms <= 30000, "bounded rich UI request required");

    return {{"op", "ui"},
            {"surfaces", Json::array({"media_primary", "media_secondary"})},
            {"scope", {{"windows", "all_attached"}}},
            {"timeout_ms", timeout_ms}};
}

Json android_candidate_ui_observation(Json response, unsigned secondary_display) {
    need(secondary_display > 0, "actual secondary UI display required");
    auto result = runtime::normalize_ui_observation(std::move(response));

    for (const auto &screen : result.at("screens")) {
        const unsigned expected = screen.at("screen") == "primary" ? 0 : secondary_display;
        need(screen.at("display_id") == expected, "rich UI display differs from provider");
        need(screen.value("scope", std::string{}) == "all_attached" && screen.contains("nodes") &&
                     !screen.at("nodes").empty(),
             "actual attached UI nodes required on each display");

        for (const auto *key : {"complete", "metadata_complete", "enumeration_complete"}) {
            need(screen.contains(key) && screen.at(key).is_boolean(),
                 "explicit rich UI coverage required");
        }

        need(screen.contains("unavailable_windows") && screen.at("unavailable_windows").is_array(),
             "explicit unavailable UI windows required");
        const bool complete = screen.at("complete").get<bool>();
        need(!complete || (screen.at("metadata_complete") == true &&
                           screen.at("enumeration_complete") == true &&
                           screen.at("unavailable_windows").empty()),
             "rich UI completeness contradicts coverage");
        need(screen.at("status") == (complete ? "ok" : "partial"),
             "rich UI status contradicts completeness");

        for (const auto &node : screen.at("nodes")) {
            need(node.value("bridge_version", Json()) == 1 && node.contains("privacy") &&
                         node.at("privacy").is_object(),
                 "actual bridge-v1 UI metadata required");

            for (const auto *key : {"sensitive", "editable", "password"}) {
                need(node.at("privacy").contains(key) && node.at("privacy").at(key).is_boolean(),
                     "known rich UI privacy verdict required");
            }

            need(node.at("privacy").contains("input_type") &&
                         (node.at("privacy").at("input_type").is_null() ||
                          node.at("privacy").at("input_type").is_number_integer()),
                 "explicit rich UI input type or unknown required");
            const auto status = node.value("text_status", std::string{});
            need(status == "available" || status == "redacted" || status == "none",
                 "known rich UI text status required");
        }
    }

    return result;
}

Json save_android_candidate_ui_observation(const std::filesystem::path &directory, const Json &raw,
                                           unsigned secondary_display) {
    write_private_json(directory / "ui-observation-raw.json", raw, 6 * 1024 * 1024);
    const auto normalized = android_candidate_ui_observation(raw, secondary_display);
    // Two screens: at most 24000 nodes and 128 windows, two rectangles each.
    // Each array-to-object rectangle adds less than 64 bytes; 6MiB + that
    // expansion and bounded top-level normalization stays below 10MiB.
    write_private_json(directory / "ui-observation.json", normalized, 10 * 1024 * 1024);

    return normalized;
}

int android_candidate_cold_command_timeout(const std::vector<std::string> &command) {
    return !command.empty() && command.front() == "sha256sum" ? 120000 : 10000;
}

std::vector<std::string> android_home_role_holders(std::string_view dump) {
    std::vector<std::string> holders;
    bool home = false;
    std::istringstream input{std::string(dump)};

    for (std::string line; std::getline(input, line);) {
        const auto first = line.find_first_not_of(" \t"), last = line.find_last_not_of(" \t\r");
        const auto field = first == std::string::npos ? std::string{}
                                                      : line.substr(first, last - first + 1);

        if (!home) {
            home = field == "name=android.app.role.HOME";
            continue;
        }

        if (!field.starts_with("holders=")) {
            break;
        }

        std::istringstream names(field.substr(8));

        for (std::string name; std::getline(names, name, ',');) {
            name.erase(0, name.find_first_not_of(' '));

            if (!name.empty()) {
                holders.push_back(name);
            }
        }
    }

    return holders;
}

std::optional<std::vector<std::string>> android_persisted_home_role_holders(std::string_view xml) {
    const std::string_view open = R"xml(<role name="android.app.role.HOME")xml";
    const auto begin = xml.find(open);

    if (begin == std::string_view::npos) {
        return std::nullopt;
    }

    const auto header_end = xml.find('>', begin);

    if (header_end == std::string_view::npos) {
        return std::nullopt;
    }

    std::vector<std::string> holders;

    if (xml[header_end - 1] == '/') {
        return holders;
    }

    const auto end = xml.find("</role>", header_end);

    if (end == std::string_view::npos) {
        return std::nullopt;
    }

    const std::string body(xml.substr(header_end + 1, end - header_end - 1));
    const std::regex holder(R"xml(<holder\s+name="([^"]+)"\s*/>)xml");

    for (auto it = std::sregex_iterator(body.begin(), body.end(), holder);
         it != std::sregex_iterator(); ++it) {
        holders.push_back((*it)[1].str());
    }

    return holders;
}

namespace {
constexpr int home_role_cold_ms = 60000;

std::string joined_holders(const std::vector<std::string> &holders) {
    std::string result;

    for (const auto &holder : holders) {
        result += (result.empty() ? "" : ",") + holder;
    }

    return result.empty() ? "none" : result;
}
} // namespace

void android_candidate_home_role(
        unsigned api, const std::string &package,
        const std::function<std::string(const std::vector<std::string> &)> &shell,
        const AndroidCandidatePoll &poll) {
    if (api < 30) {
        return;
    }

    // The stock API 30 su domain cannot find role_service. PackageManager makes the
    // RoleManager request in system_server and prints Success only after its callback.
    const auto result = shell({"cmd", "package", "set-home-activity", "--user", "0", package});

    if (trim(result) != "Success") {
        throw VoyemuError("HOME_NOT_PERSISTED", "HOME role request was not acknowledged");
    }

    (void)poll;
    logging::write(logging::Level::debug, "prepare", "HOME role request acknowledged",
                   {{"package", package}});
}

Json android_candidate_home_role_persisted(
        unsigned api, const std::string &package, const std::string &component,
        const std::string &previous_boot,
        const std::function<std::string(const std::vector<std::string> &)> &shell,
        const AndroidCandidatePoll &poll) {
    if (api < 30) {
        return nullptr;
    }

    const auto boot = shell({"cat", "/proc/sys/kernel/random/boot_id"});
    const std::regex boot_id("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");

    if (!std::regex_match(previous_boot, boot_id) || !std::regex_match(boot, boot_id) ||
        boot == previous_boot || shell({"id", "-u"}) != "2000" ||
        shell({"id", "-Z"}) != "u:r:shell:s0") {
        throw VoyemuError("HOME_NOT_PERSISTED", "HOME persistence requires a new stock shell boot");
    }

    std::vector<std::string> holders;
    std::string resolved, activity;

    if (!poll(
                [&] {
                    // Read the real user 0 RoleManager state, not a resolver's priority fallback.
                    std::string user_dump;
                    bool user_zero = false;

                    for (const auto &line : lines(shell({"dumpsys", "role"}))) {
                        const auto field = trim(line);

                        if (field.starts_with("user_id=")) {
                            if (user_zero) {
                                break;
                            }

                            user_zero = field == "user_id=0";
                        } else if (user_zero) {
                            user_dump += line + "\n";
                        }
                    }

                    holders = android_home_role_holders(user_dump);
                    resolved = trim(shell({"cmd", "package", "resolve-activity", "--brief",
                                           "--user", "0", "-a", "android.intent.action.MAIN", "-c",
                                           "android.intent.category.HOME"}));

                    activity = resolved_home_component(resolved, package).value_or(std::string{});

                    return holders == std::vector<std::string>{package} && !activity.empty() &&
                           activity == expanded(component) &&
                           shell({"cat", "/proc/sys/kernel/random/boot_id"}) == boot &&
                           shell({"id", "-u"}) == "2000" && shell({"id", "-Z"}) == "u:r:shell:s0";
                },
                home_role_cold_ms)) {
        throw VoyemuError("HOME_NOT_PERSISTED", "cold HOME role/activity differs: " +
                                                        joined_holders(holders) + "; " + resolved);
    }

    return {{"id", "home-role-persistence"},
            {"method", "cold-role-manager"},
            {"previous_boot_id", previous_boot},
            {"boot_id", boot},
            {"user", 0},
            {"uid", 2000},
            {"context", "u:r:shell:s0"},
            {"role_holders", holders},
            {"home_activity", activity},
            {"home_resolver_output", resolved},
            {"expected_home_activity", expanded(component)},
            {"passed", true}};
}

bool android_candidate_package_settings_flushed(const std::string &xml, const Json &config,
                                                const std::optional<std::string> &home_query) {
    for (const auto &command : android_candidate_start_commands({{"configure", config}})) {
        const auto &component = command.back();
        const auto package = component.substr(0, component.find('/'));
        std::smatch entry;
        const std::regex package_entry("<pkg\\b[^>]*\\sname=\"" + regex_escape(package) +
                                       "\"[^>]*>");

        // The acknowledged start clears stopped in memory before PackageManager writes the XML.
        if (!std::regex_search(xml, entry, package_entry) ||
            std::regex_search(entry.str(), std::regex(R"xml(\sstopped="true")xml"))) {
            return false;
        }
    }

    for (const auto &name : config.value("disabled", Json::array())) {
        if (!std::regex_search(xml, std::regex("name=\"" + regex_escape(name.get<std::string>()) +
                                               "\"[^>]*enabled=\"3\""))) {
            return false;
        }
    }

    for (const auto &name : config.value("uninstalled", Json::array())) {
        if (!std::regex_search(xml, std::regex("name=\"" + regex_escape(name.get<std::string>()) +
                                               "\"[^>]*inst=\"false\""))) {
            return false;
        }
    }

    if (!config.contains("homeActivity")) {
        return true;
    }

    const auto wanted = expanded(config.at("homeActivity").get<std::string>());
    const auto begin = xml.find("<preferred-activities>"),
               end = xml.find("</preferred-activities>", begin);

    if (begin == std::string::npos || end == std::string::npos) {
        return false;
    }

    std::size_t at = begin;

    while ((at = xml.find("<item ", at)) != std::string::npos && at < end) {
        const auto header_end = xml.find('>', at), item_end = xml.find("</item>", header_end);

        if (header_end == std::string::npos || item_end == std::string::npos || item_end > end) {
            return false;
        }

        const auto header = xml.substr(at, header_end - at + 1);
        std::smatch name;

        if (std::regex_search(header, name, std::regex(R"xml(\sname="([^"]+)")xml")) &&
            expanded(name[1].str()) == wanted) {
            const auto filter = xml.find("<filter", header_end),
                       filter_end = xml.find("</filter>", filter);

            if (filter != std::string::npos && filter_end != std::string::npos &&
                filter < item_end && filter_end < item_end &&
                std::string_view(" >\t\r\n").find(xml[filter + 7]) != std::string_view::npos) {
                const auto body = xml.substr(filter, filter_end - filter);

                if (std::regex_search(
                            body,
                            std::regex(
                                    R"xml(<action\b[^>]*\sname="android\.intent\.action\.MAIN"[^>]*/?>)xml")) &&
                    std::regex_search(
                            body,
                            std::regex(
                                    R"xml(<cat\b[^>]*\sname="android\.intent\.category\.HOME"[^>]*/?>)xml"))) {
                    if (!home_query) {
                        return true;
                    }

                    std::smatch always;

                    if (std::regex_search(header, always,
                                          std::regex(R"xml(\salways="([^"]*)")xml")) &&
                        !std::regex_match(always[1].str(), std::regex("true", std::regex::icase))) {
                        return false;
                    }

                    std::smatch count;

                    if (!std::regex_search(header, count,
                                           std::regex(R"xml(\sset="([0-9]+)")xml"))) {
                        return false;
                    }

                    const auto entries = xml.substr(header_end + 1, filter - header_end - 1);
                    const std::regex set_tag(R"xml(<set\b[^>]*\sname="([^"]+)"[^>]*/?>)xml");
                    std::vector<std::string> saved;

                    for (auto it = std::sregex_iterator(entries.begin(), entries.end(), set_tag);
                         it != std::sregex_iterator(); ++it) {
                        saved.push_back(expanded((*it)[1].str()));
                    }

                    if (saved.empty()) {
                        return false;
                    }

                    try {
                        if (std::stoull(count[1].str()) != saved.size()) {
                            return false;
                        }
                    } catch (...) {
                        return false;
                    }

                    std::vector<std::string> current;

                    for (const auto &value : lines(*home_query)) {
                        if (std::regex_match(value,
                                             std::regex("[A-Za-z0-9_.$]+/[A-Za-z0-9_.$]+"))) {
                            current.push_back(expanded(value));
                        }
                    }

                    if (current.size() != saved.size()) {
                        return false;
                    }

                    for (const auto &value : current) {
                        if (std::find(saved.begin(), saved.end(), value) == saved.end()) {
                            return false;
                        }
                    }

                    return true;
                }
            }
        }

        at = item_end + 7;
    }

    return false;
}

std::map<std::string, std::string>
android_candidate_sdk_environment(const std::filesystem::path &sdk, bool windows,
                                  std::string_view inherited_path) {
    need(sdk.is_absolute() && sdk.lexically_normal() == sdk,
         "explicit normalized absolute SDK root required");
    auto environment = android_sdk_environment(sdk, windows, inherited_path);
    environment["ANDROID_HOME"] = path_utf8(sdk);
    environment["ANDROID_SDK_ROOT"] = path_utf8(sdk);

    return environment;
}

std::vector<std::string> android_candidate_art_verify_packages(const Json &profile) {
    if (!passion_platform(profile) || !profile.contains("android") ||
        native_base_identity(profile.at("android")).api != 30 || !profile.contains("original") ||
        !profile.at("original").contains("LY_Car")) {
        return {};
    }

    std::vector<std::string> packages{"com.voyah.car"};

    if (profile.at("original").contains("LY_Launcher") && profile.contains("patches") &&
        profile.at("patches").contains("LY_Launcher")) {
        for (const auto &step :
             profile.at("patches").at("LY_Launcher").value("steps", Json::array())) {
            if (step == "passion-api30-launcher-audio.json") {
                packages.push_back("com.voyah.os.carlauncher");
                break;
            }
        }
    }

    if (profile.contains("patches") && profile.at("patches").contains("LY_AVM")) {
        const auto &patch = profile.at("patches").at("LY_AVM");
        const auto steps = patch.value("steps", Json::array());

        if (std::find(steps.begin(), steps.end(), Json("passion-api30-avm-nexus.json")) !=
            steps.end()) {
            need(profile.at("original").contains("LY_AVM"),
                 "AVM ART verification requires original APK");
            const auto &original = profile.at("original").at("LY_AVM");
            need(original.value("sha256", std::string{}) ==
                                 "ca78d415246c5be5c892d93a1b90c9dc19a638024af3ec61877c309cee7b8ecb" &&
                         original.value("source", Json::object()).value("package", std::string{}) ==
                                 "com.voyah.avm" &&
                         patch.value("input", std::string{}) == "original:LY_AVM" &&
                         patch.value("type", std::string{}) == "apk" &&
                         steps == Json::array({"passion-api30-media-libraries.json",
                                               "passion-api30-avm-nexus.json"}),
                 "exact guarded AVM ART package contract required");
            const auto installs = profile.value("install", Json::array());
            need(std::count(installs.begin(), installs.end(),
                            Json{{"artifact", "patched:LY_AVM"},
                                 {"type", "file"},
                                 {"target", "/system/priv-app/LY_AVM/LY_AVM.apk"},
                                 {"mode", "0644"}}) == 1,
                 "guarded AVM ART verification requires exactly one installed APK");
            packages.push_back("com.voyah.avm");
        }
    }

    return packages;
}

std::string android_candidate_command_log(const std::vector<std::string> &arguments) {
    if (arguments.empty()) {
        return {};
    }

    std::size_t command = 0;

    if (arguments.front() == "sh") {
        if (arguments.size() < 7 || arguments[1] != "-c" ||
            arguments[2] != art_diagnostic_script() || arguments[3] != "voyemu-art" ||
            !hex_text(arguments[4], 32) || arguments[5] != "/data/local/tmp") {
            return {};
        }

        command = 6;
    } else if (arguments.front() == "/system/bin/env") {
        if (arguments.size() < 4 || arguments[1] != "ANDROID_ROOT=/system" ||
            arguments[2] != "ANDROID_DATA=/system/framework/arm64" ||
            arguments[3] != "/system/bin/patchoat") {
            return {};
        }

        command = 3;
    }

    if (arguments[command] == "/system/bin/patchoat") {
        return "boot-image-relocation.log";
    }

    if (arguments[command] != "/system/bin/dex2oat" &&
        arguments[command] != "/apex/com.android.art/bin/dex2oat64" &&
        arguments[command] != "/apex/com.android.art/bin/dex2oat32") {
        return {};
    }

    for (std::size_t i = command + 1; i < arguments.size(); ++i) {
        if (arguments[i].starts_with("--image=") && arguments[i].size() > 8) {
            return arguments[command] == "/apex/com.android.art/bin/dex2oat32"
                           ? "boot-image-compile-x86.log"
                           : "boot-image-compile.log";
        }
    }

    return "system-server-" +
           sha256_bytes(Json(std::vector<std::string>(arguments.begin() + command, arguments.end()))
                                .dump())
                   .substr(0, 16) +
           ".log";
}

std::vector<std::string> android_candidate_boot_compile_diagnostic_command(const Json &profile,
                                                                           const std::string &nonce,
                                                                           const std::string &isa) {
    need(android_candidate_api(profile) == 30 && hex_text(nonce, 32),
         "exact API30 compiler diagnostic owner required");
    const auto command = api30_framework_boot::command(profile, isa);
    std::vector<std::string> result = {"sh",         "-c",  art_diagnostic_script(),
                                       "voyemu-art", nonce, "/data/local/tmp"};
    result.insert(result.end(), command.begin(), command.end());

    return result;
}

std::vector<std::vector<std::string>> android_candidate_start_commands(const Json &profile) {
    const auto config = profile.value("configure", Json::object());

    need(config.is_object(), "configure object required");
    const auto starts = config.value("start", Json::array());
    need(starts.is_array() && starts.size() <= 64, "bounded service start array required");
    std::vector<std::vector<std::string>> result;

    for (const auto &entry : starts) {
        std::string component, mode = "foreground-service";

        if (entry.is_string()) {
            component = entry.get<std::string>();
        } else {
            need(entry.is_object() && entry.size() == 2 && entry.contains("component") &&
                         entry.contains("mode") && entry.at("component").is_string() &&
                         entry.at("mode").is_string(),
                 "exact service start object required");
            component = entry.at("component").get<std::string>();
            mode = entry.at("mode").get<std::string>();
        }

        need(component.size() <= 512 &&
                     std::regex_match(
                             component,
                             std::regex("[A-Za-z0-9_]+(\\.[A-Za-z0-9_]+)+/[A-Za-z0-9_.$]+")),
             "service component invalid");
        need(mode == "service" || mode == "foreground-service", "unsupported service start mode");
        result.push_back({"am", mode == "service" ? "start-service" : "start-foreground-service",
                          "-n", component});
    }

    return result;
}

Json android_candidate_binder_probe(const Json &required, const ProcessResult &probe) {
    Json missing = Json::array();

    for (const auto &name : required) {
        if (!std::regex_search(probe.output,
                               std::regex("(?:^|\\n)\\s*\\d+\\s+" +
                                          regex_escape(name.get<std::string>()) + ":\\s*\\["))) {
            missing.push_back(name);
        }
    }

    return {{"ready", probe.exit_code == 0 && !probe.timed_out && missing.empty()},
            {"missing", missing},
            {"exit_code", probe.exit_code},
            {"timed_out", probe.timed_out},
            {"output", probe.output.substr(0, 512 * 1024)},
            {"output_truncated", probe.output.size() > 512 * 1024}};
}

Json android_candidate_vehicle_observer_policy(const Json &profile) {
    if (record_declares(profile, ProfilePlatform::qinggan09, ProfileBoard::nxp)) {
        need(android_candidate_api(profile) == 28,
             "NXP vehicle observation requires an API28 source profile");

        return {{"id", "vehicle-observer"},
                {"status", "unsupported"},
                {"supported", false},
                {"reason", "NXP profile has no source-backed vehicle observer"}};
    }

    if (!passion_platform(profile)) {
        return {{"supported", true}};
    }

    need(android_candidate_api(profile) == 30,
         "Passion vehicle observation requires an API30 developer profile");

    return {{"id", "vehicle-observer"},
            {"status", "unsupported"},
            {"supported", false},
            {"reason", "Passion developer profile has no source-backed vehicle observer"}};
}

void validate_android_candidate_checks(const Json &profile, const Json &checks) {
    const auto fail = [](const std::string &reason) {
        throw VoyemuError("ANDROID_CANDIDATE_CHECKS", reason);
    };

    if (!checks.is_array() || checks.empty() || checks.size() > 8192) {
        fail("bounded nonempty cold check array required");
    }

    // The cold producer records the profile's own observer policy as its declaration; the exact
    // source policy of the validated profile is the only unsupported row a candidate may carry.
    const auto unsupported = android_candidate_vehicle_observer_policy(profile);
    const bool declares_unsupported = !unsupported.at("supported").get<bool>();
    unsigned declarations = 0, executed = 0;

    for (std::size_t index = 0; index < checks.size(); ++index) {
        const auto &row = checks.at(index);
        const auto location = "checks[" + std::to_string(index) + "]";

        if (!row.is_object() || !row.contains("id") || !row.at("id").is_string()) {
            fail(location + ": check object with string id required");
        }

        const auto id = row.at("id").get<std::string>();

        if (id.empty() || id.size() > 512 || id.find_first_of("\r\n") != std::string::npos) {
            fail(location + ": bounded check id required");
        }

        const auto context = location + " (" + id + ")";
        const bool declaration = (declares_unsupported && id == "vehicle-observer") ||
                                 (row.contains("supported") && (!row.at("supported").is_boolean() ||
                                                                row.at("supported") == false)) ||
                                 (row.contains("status") && row.at("status") == "unsupported");

        if (declaration) {
            if (row != unsupported) {
                fail(context + ": exact source-declared unsupported vehicle observer required");
            }

            if (++declarations != 1) {
                fail(context + ": duplicate unsupported vehicle observer declaration");
            }

            continue;
        }

        if (!row.contains("passed") || !row.at("passed").is_boolean() || row.at("passed") != true) {
            fail(context + ": executed cold check requires explicit passed=true");
        }

        ++executed;
    }

    // A real cold receipt carries the executed evidence of its verification; the observer
    // declaration alone never substitutes for a performed positive check.
    if (executed < 1) {
        fail("executed positive cold check required");
    }

    if (declares_unsupported && declarations != 1) {
        fail("exact unsupported vehicle observer declaration missing");
    }
}

std::optional<unsigned> android_candidate_secondary_provider(const Json &profile,
                                                             const std::string &displays) {
    const bool passion = passion_platform(profile);

    need(passion || qinggan11_platform(profile),
         "API30 source-owned secondary provider scope required");
    need(android_candidate_api(profile) == 30,
         "API30 display readiness requires a supported source profile");
    const auto android = android_screens(profile.at("displays"));
    need(android.size() >= 2 &&
                 (passion ? profile.at("original").at("LY_Launcher").at("sha256") ==
                                    "4032f14c0fc49fd52514737309d2af67c9d4ff9340dd534874f46cbe2e748c00"
                          : qinggan11_reviewed_launcher(profile)),
         "two-display source Launcher contract required");
    const auto width = android.at(1).width, height = android.at(1).height;
    need(width >= 64 && width <= 8192 && height >= 64 && height <= 8192,
         "bounded developer display dimensions required");

    if (displays.size() > 128 * 1024) {
        return std::nullopt;
    }

    const std::regex header(R"((?:^|\n)\s*Display (\d+):)"),
            provider(
                    R"((?:^|\n)\s*mPrimaryDisplayDevice=(?:Emulator2D|Emulator 2D Display)\r?(?:\n|$))");
    std::vector<std::pair<std::size_t, unsigned>> ids;

    for (auto it = std::sregex_iterator(displays.begin(), displays.end(), header);
         it != std::sregex_iterator(); ++it) {
        ids.emplace_back(static_cast<std::size_t>(it->position()),
                         static_cast<unsigned>(std::stoul((*it)[1])));
    }

    std::optional<unsigned> secondary;

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto end = i + 1 < ids.size() ? ids[i + 1].first : displays.size();
        const auto block = displays.substr(ids[i].first, end - ids[i].first);

        if (!ids[i].second || !std::regex_search(block, provider) ||
            block.find("real " + std::to_string(width) + " x " + std::to_string(height)) ==
                    std::string::npos ||
            block.find("state ON") == std::string::npos) {
            continue;
        }

        if (secondary) {
            return std::nullopt;
        }

        secondary = ids[i].second;
    }

    return secondary;
}

std::optional<unsigned> android_candidate_secondary_display_ready(const Json &profile,
                                                                  const std::string &displays,
                                                                  const std::string &windows) {
    const bool passion = passion_platform(profile);

    if (!passion && !qinggan11_platform(profile)) {
        const auto &definition =
                profile.contains("displays")
                        ? profile
                        : embedded_profile(profile.at("id").get<std::string>()).at("definition");
        const auto secondary = find_screen(android_screens(definition.at("displays")), "secondary");

        return secondary ? api28_secondary_display(*secondary, displays, windows) : std::nullopt;
    }

    if (windows.size() > 128 * 1024) {
        return std::nullopt;
    }

    const auto secondary = android_candidate_secondary_provider(profile, displays);
    const auto component =
            passion ? "com.voyah.os.carlauncher/com.voyah.os.carlauncher.second.LauncherActivityMainSecond"
                    : "com.qinggan.app.launcher/com.qinggan.secondlauncher.activity.SecondMainActivity";

    if (!secondary || !visible(windows, component, *secondary)) {
        return std::nullopt;
    }

    return secondary;
}

std::vector<std::string> android_candidate_capture_arguments(const Json &profile, bool capture,
                                                             unsigned port) {
    if (!capture) {
        return {};
    }

    const bool nxp = record_declares(profile, ProfilePlatform::qinggan09, ProfileBoard::nxp) &&
                     android_candidate_api(profile) == 28,
               qinggan11 = qinggan11_platform(profile);
    need(nxp || ((passion_platform(profile) || qinggan11) && android_candidate_api(profile) == 30),
         "frame capture requires an exact supported source profile");

    if (qinggan11 && profile.at("original").contains("Launcher")) {
        need(qinggan11_reviewed_launcher(profile), "exact qinggan11 capture inputs required");
    }

    need(port >= 5554 && port <= 5682 && port % 2 == 0, "bounded candidate capture port required");
    const auto android = android_screens(profile.at("displays"));
    need(android.size() >= 2, "two developer displays required");

    // The native capture covers the multimedia screens.
    for (std::size_t i = 0; i < 2; ++i) {
        need(android[i].width == 1920 && android[i].height == 720,
             "native SDK capture requires declared1920x720 without scaling");
    }

    return {"-grpc", std::to_string(port + 30000), "-grpc-use-token"};
}

std::string android_candidate_cpu_config(const Json &profile) {
    const auto emulator = profile.value("emulator", Json::object());

    if (!emulator.contains("cores")) {
        return {};
    }

    const auto value = emulator.at("cores");
    need(value.is_number_integer() && value >= 1 && value <= 8,
         "candidate CPU cores must be an integer in1..8");

    return "hw.cpu.ncore=" + std::to_string(value.get<unsigned>()) + "\n";
}

void android_candidate_require_unused_root_image(const std::filesystem::path &image) {
    ordinary(image);
    const auto use = os::file_use(image);
    need(use != os::FileUse::unknown, "root layout holder check unavailable");
    need(use == os::FileUse::unused, "root layout image has live holder");
}

std::optional<CleanBasePartition> android_candidate_api30_root_layout(const Json &profile) {
    if (!qinggan11_platform(profile)) {
        return std::nullopt;
    }

    const auto &android = profile.at("android");
    need(native_base_api(android) == 30, "exact API30 root layout profile required");
    const auto system = native_clean_base(android).system;
    constexpr auto image_max = 4ULL << 30;
    need(system.offset && system.offset < image_max && system.offset % 4096 == 0 && system.bytes &&
                 system.bytes <= image_max - system.offset && system.bytes % 4096 == 0,
         "bounded aligned API30 system extent required");

    return system;
}

int android_candidate_factory_timeout_ms(const Json &profile, bool uses_native_bridge) {
    const auto base = native_base_identity(profile.at("android"));
    int limit = base.api == 30 ? 600000 : AndroidCandidateRequest::default_timeout_ms;

    if (uses_native_bridge) {
        // Donor installation, verification and compilation of the second instruction set.
        limit += 300000;

        if (base.api == 30 && base.abi == "x86_64" &&
            android_candidate_api30_root_layout(profile)) {
            // The x86 Qinggan11 factory also copies and rewrites a larger system image.
            limit += android_candidate_x86_root_layout_timeout_ms;
        }

        if (base.api == 30 && base.abi == "x86_64" && passion_platform(profile)) {
            // Passion materializes its system image and checks the installed OEM files again after
            // boot.
            limit += 600000;
        }
    }

    return limit;
}

ScratchPlan machine_preparation_detail::candidate_scratch_plan(const Json &profile,
                                                               std::uint64_t payload) {
    const bool original_navi = original_navi_requested(profile);

    if (original_navi) {
        original_navi_preflight(profile, android_candidate_api(profile));
    }

    const bool qinggan11 = qinggan11_platform(profile);

    if (qinggan11) {
        (void)android_candidate_api30_root_layout(profile);
    }

    if (!original_navi && !qinggan11) {
        if (!passion_platform(profile)) {
            return {};
        }

        const auto originals = profile.value("original", Json::object());

        if (!originals.contains("LY_Camera") && !originals.contains("LY_Video") &&
            !originals.contains("LY_AVM")) {
            return {};
        }

        need(originals.contains("LY_Camera") && originals.contains("LY_Video") &&
                     originals.contains("LY_AVM") && android_candidate_api(profile) == 30,
             "complete finite Passion API30 media scratch required");
    }

    // The scratch is seeded into the stock dynamic system image that a machine system base
    // replaces.
    need(android_system_base(profile).is_null(),
         "machine system base cannot take an overlay scratch");
    need(payload > 0 && payload <= 2ULL << 30, "bounded system install payload required");
    // The bound on payload also bounds the numerator and both round-ups.
    const auto required = ((payload + (384ULL << 20)) * 5 + 3) / 4;
    const auto quantum = required <= lp_scratch_size_limit ? 256ULL << 20 : 16ULL << 20;
    const auto bytes = (required + quantum - 1) / quantum * quantum;
    const auto target = profile.value("target", Json::object());
    const bool sdk = target.value("preparation", "") == "sdk";
    const auto &android = profile.at("android");
    const auto base = native_base_identity(android);

    if (original_navi && qinggan11 && sdk && target.value("name", "") == "arm" &&
        target.value("guestAbi", "") == "arm64-v8a") {
        need(base.api == 30 && base.abi == "arm64-v8a" && !android.contains("native_bridge") &&
                     qinggan11_startup_android(profile) &&
                     std::ranges::any_of(
                             embedded_profile_catalog(),
                             [&](const Json &record) {
                                 const auto &trusted = record.at("definition");

                                 return original_navi_requested(trusted) &&
                                        trusted.at("acquisition").at("images").at("system") ==
                                                profile.at("acquisition")
                                                        .at("images")
                                                        .at("system") &&
                                        trusted.at("android") == android;
                             }),
             "pinned ARM64 SDK recipe required");
        need(bytes <= lp_scratch_arm_sdk_size_limit,
             "system install payload exceeds the ARM64 SDK scratch budget of 2144 MiB");

        return {bytes, LpScratchPlacement::grow_arm64_sdk_terminal_super, lp_scratch_growth_limit};
    }

    if (bytes > lp_scratch_size_limit) {
        need(sdk && target.value("guestAbi", "") == "x86_64",
             "system install payload exceeds the scratch budget of 2 GiB");
        need(base.api == 30 && base.abi == "x86_64",
             "extended scratch requires a pinned API30 x86_64 SDK base");
        (void)native_base_pin(android, "images", "system.img");
        need(bytes <= lp_scratch_x86_sdk_size_limit,
             "system install payload exceeds the API30 x86_64 SDK scratch budget of 2112 MiB");
    }

    if (base.abi == "x86_64") {
        return {bytes, LpScratchPlacement::grow_x86_sdk_terminal_super, lp_scratch_max_growth};
    }

    if (passion_platform(profile)) {
        return {bytes, LpScratchPlacement::grow_terminal_super, lp_scratch_growth_limit};
    }

    return {bytes};
}

std::uint64_t android_candidate_overlay_scratch_bytes(const Json &profile, std::uint64_t payload) {
    return candidate_scratch_plan(profile, payload).bytes;
}

std::vector<ZipEntry>
android_candidate_system_native_libraries(const Json &entry, const std::vector<ZipEntry> &inventory,
                                          std::string_view manifest, std::string_view abi) {
    if (!entry.contains("target")) {
        return {};
    }

    const auto target = entry.at("target").get<std::string>();
    guest_path(target);
    need(std::regex_match(
                 target,
                 std::regex(
                         R"(/system/(?:system_ext/)?(?:priv-app|app)/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+\.apk)")),
         "confined system APK native target required");
    bool extract = true;
    unsigned declarations = 0;
    std::istringstream xml{std::string(manifest)};

    for (std::string line; std::getline(xml, line);) {
        if (line.find("extractNativeLibs(") != std::string::npos) {
            need(++declarations == 1, "duplicate native extraction attribute");
            const auto at = line.find('=');
            need(at != std::string::npos, "native extraction attribute value required");
            const auto value = trim(line.substr(at + 1));
            need(value == "true" || value == "false" || value == "(type 0x12)0xffffffff" ||
                         value == "(type 0x12)0x0",
                 "native extraction boolean required");
            extract = value == "true" || value == "(type 0x12)0xffffffff";
        }
    }

    if (!extract) {
        return {};
    }

    std::vector<ZipEntry> out;
    std::set<std::string> names;
    std::uint64_t bytes = 0;
    const auto folder = "lib/" + std::string(abi) + "/";
    need(abi == "arm64-v8a" || abi == "x86_64" || abi == "x86", "native library ABI unsupported");

    for (const auto &file : inventory) {
        if (!file.directory && file.name.starts_with(folder)) {
            need(std::regex_match(file.name.substr(folder.size()),
                                  std::regex(R"(lib[A-Za-z0-9_.+-]+\.so)")),
                 "ordinary shared library required");
            auto basename = std::filesystem::path(file.name).filename().generic_string();

            for (char &c : basename) {
                if (c >= 'A' && c <= 'Z') {
                    c += 32;
                }
            }

            need(file.bytes > 0 && file.bytes <= 64ULL << 20 &&
                         file.bytes <= (512ULL << 20) - bytes && names.insert(basename).second &&
                         out.size() < 512,
                 "bounded portable unique shared libraries required");
            bytes += file.bytes;
            out.push_back(file);
        }
    }

    return out;
}

std::string android_candidate_merged_lines(std::string_view guest, std::string_view source) {
    std::string merged(guest);
    const auto existing = lines(merged);

    for (const auto &line : lines(source)) {
        if (std::find(existing.begin(), existing.end(), line) == existing.end()) {
            if (!merged.empty() && !merged.ends_with('\n')) {
                merged += '\n';
            }

            merged += line + "\n";
        }
    }

    return merged;
}

std::vector<std::string> android_guest_native_abis(std::string_view guest_abi) {
    // An x86_64 guest runs 64-bit and 32-bit x86 processes natively; ARM code of other APKs runs
    // through its Native Bridge.
    if (guest_abi == "x86_64") {
        return {"x86_64", "x86"};
    }

    return {"arm64-v8a"};
}

unsigned android_candidate_api(const Json &profile) {
    return native_base_api(profile.at("android"));
}

void validate_android_candidate_cache_image(std::string_view header, std::uint64_t bytes) {
    need(bytes == 69206016 && header.size() == 1082,
         "registered formatted Android cache extent required");
    need(static_cast<unsigned char>(header[1080]) == 0x53 &&
                 static_cast<unsigned char>(header[1081]) == 0xef,
         "exported Android cache ext4 magic required");
}

Json android_candidate_privileged_apk_check(const Json &entry, const std::string &package,
                                            const std::string &effective, const std::string &dump) {
    const auto target = privileged_apk_target(entry);

    need(package == entry.at("package").get<std::string>(), "privileged package identity differs");
    guest_path(effective);
    need(dump.size() <= 4ULL << 20, "bounded package state required");
    const auto section = dump.find("Packages:\n");
    need(section != std::string::npos &&
                 dump.find("Packages:\n", section + 10) == std::string::npos,
         "unique active Packages section required");
    auto section_end = dump.find("\nHidden system packages:", section);
    const auto shared = dump.find("\nShared users:", section);

    if (shared != std::string::npos && (section_end == std::string::npos || shared < section_end)) {
        section_end = shared;
    }

    const auto active = dump.substr(
            section, section_end == std::string::npos ? std::string::npos : section_end - section);
    const auto marker = "  Package [" + package + "] (";
    const auto begin = active.find(marker);
    need(begin != std::string::npos &&
                 active.find(marker, begin + marker.size()) == std::string::npos,
         "unique active package state required");
    const auto end = active.find("\n  Package [", begin + marker.size());
    const auto block = active.substr(begin,
                                     end == std::string::npos ? std::string::npos : end - begin);
    std::smatch flags, private_flags, code;
    need(std::regex_search(block, flags, std::regex(R"((?:^|\n)\s*flags=\[([^\]]*)\])")) &&
                 std::regex_search(block, private_flags,
                                   std::regex(R"((?:^|\n)\s*privateFlags=\[([^\]]*)\])")) &&
                 std::regex_search(block, code, std::regex(R"((?:^|\n)\s*codePath=([^\r\n]+))")),
         "actual package flags/codePath missing");
    const auto has = [](const std::string &value, const char *token) {
        return std::regex_search(value, std::regex(std::string(R"(\b)") + token + R"(\b)"));
    };
    need(has(flags[1].str(), "SYSTEM") && has(private_flags[1].str(), "PRIVILEGED"),
         "APK is not actually system/privileged");
    const bool updated = has(flags[1].str(), "UPDATED_SYSTEM_APP");
    need(trim(code[1].str()) == std::filesystem::path(effective).parent_path().generic_string(),
         "effective package codePath differs");
    need(effective == target || (updated && effective.starts_with("/data/app/") &&
                                 effective.ends_with("/base.apk")),
         "effective APK is neither its system base nor a real updated system package");

    return {{"id", "privileged-apk:" + package},
            {"passed", true},
            {"system_base", target},
            {"effective_apk", effective},
            {"updated_system_app", updated},
            {"privileged", true}};
}

bool android_candidate_home_priorities_ready(const Json &wanted, const std::string &query) {
    if (!wanted.is_object() || wanted.empty() || wanted.size() > 16 || query.size() > 128 * 1024) {
        return false;
    }

    std::map<std::string, int> expected, actual;

    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        if (!std::regex_match(it.key(), std::regex("[A-Za-z0-9_.]+/[A-Za-z0-9_.$]+")) ||
            !it.value().is_number_integer()) {
            return false;
        }

        const auto priority = it.value().get<std::int64_t>();

        if (priority < -1000 || priority > 1000 ||
            !expected.emplace(expanded(it.key()), static_cast<int>(priority)).second) {
            return false;
        }
    }

    std::optional<int> priority;

    for (const auto &line : lines(query)) {
        std::smatch found;

        if (std::regex_search(line, found, std::regex(R"(^priority=(-?[0-9]+)\b)"))) {
            const auto number = found[1].str();

            if (priority || number.size() > 5) {
                return false;
            }

            const int value = std::stoi(number);

            if (value < -1000 || value > 1000) {
                return false;
            }

            priority = value;
        } else if (std::regex_match(line, std::regex("[A-Za-z0-9_.]+/[A-Za-z0-9_.$]+"))) {
            if (!priority || !actual.emplace(expanded(line), *priority).second) {
                return false;
            }

            priority.reset();
        }
    }

    return !priority && actual == expected;
}

Json android_candidate_install_plan(const Json &profile, const Json &artifacts,
                                    const std::map<std::string, std::string> &base_files) {
    need(profile.at("install").is_array() && profile.at("install").size() <= 4096 &&
                 artifacts.is_object(),
         "bounded install graph required");
    Json system = Json::array(), data = Json::array(), apks = Json::array(), root = Json::array();
    std::set<std::string> targets;

    for (const auto &entry : profile.at("install")) {
        const auto ref = entry.at("artifact").get<std::string>(),
                   type = entry.at("type").get<std::string>();
        need(!ref.empty() && (type == "directory" || artifacts.contains(ref)),
             "install artifact missing: " + ref);
        const auto &artifact = type == "directory" ? Json::object() : artifacts.at(ref);

        if (type == "apk") {
            need(artifact.contains("file"), "APK file/topology required");

            if (entry.contains("target")) {
                const auto target = privileged_apk_target(entry);
                need(targets.insert(target).second, "duplicate install target");
                system.push_back(entry);
            } else {
                apks.push_back(entry);
            }

            continue;
        }

        need(type == "file" || type == "tree" || type == "directory",
             "registered install type required");
        const auto target = entry.at("target").get<std::string>();
        guest_path(target);
        need(targets.insert(target).second, "duplicate install target");
        need(type == "file" ? artifact.contains("file")
                            : type == "directory" ||
                                      artifact.contains("directory") && artifact.contains("files"),
             "artifact file/tree shape differs");
        (target.starts_with("/data/")   ? data
         : target.starts_with("/sbin/") ? root
                                        : system)
                .push_back(entry);
    }

    for (const auto &apk : system) {
        if (apk.at("type") == "apk") {
            const auto target = apk.at("target").get<std::string>();

            for (const auto &entry : profile.at("install")) {
                if (entry.at("type") == "tree") {
                    need(!target.starts_with(entry.at("target").get<std::string>() + "/"),
                         "privileged APK overlaps an installed tree");
                }
            }
        }
    }

    if (base_files.empty()) {
        return {{"system", system}, {"data", data}, {"apks", apks}, {"root", root}};
    }

    // The base is the system partition of the vehicle: what it holds stays as the vehicle has it.
    Json installed = Json::array(), contained = Json::array();

    for (const auto &entry : system) {
        if (entry.at("type") == "directory") {
            installed.push_back(entry);
            continue;
        }

        const auto ref = entry.at("artifact").get<std::string>(),
                   target = entry.at("target").get<std::string>();
        const auto &artifact = artifacts.at(ref);
        std::vector<std::pair<std::string, std::string>> files;

        if (artifact.contains("file")) {
            files.emplace_back(target, artifact.value("sha256", std::string{}));
        } else {
            for (const auto &[member, pin] : artifact.at("files").items()) {
                files.emplace_back(target + "/" + member, pin.value("sha256", std::string{}));
            }
        }

        bool held = !files.empty();

        for (const auto &[path, sha256] : files) {
            const auto found = base_files.find(path);
            const bool same = found != base_files.end() && found->second == sha256;

            if (ref.starts_with("original:") && found != base_files.end() && !same) {
                throw VoyemuError("SYSTEM_BASE",
                                  "pinned original differs from the system base at " + path);
            }

            held = held && same;
        }

        (held ? contained : installed).push_back(entry);
    }

    return {{"system", installed},
            {"data", data},
            {"apks", apks},
            {"root", root},
            {"contained", contained}};
}

std::vector<std::string> android_candidate_boot_cache_paths(const Json &profile) {
    std::set<std::string> installed;

    for (const auto &entry : profile.at("install")) {
        if (entry.value("type", std::string{}) == "file") {
            installed.insert(entry.at("target").get<std::string>());
        }
    }

    if (!installed.contains("/system/framework/framework.jar")) {
        return {};
    }

    if (android_candidate_api(profile) == 30) {
        return api30_framework_boot::paths(profile);
    }

    std::vector<std::string> paths;

    for (const char *stem :
         {"core-oj", "core-libart", "conscrypt", "okhttp", "bouncycastle", "apache-xml", "ext",
          "framework", "telephony-common", "voip-common", "ims-common",
          "android.hidl.base-V1.0-java", "android.hidl.manager-V1.0-java",
          "framework-oahl-backward-compatibility", "android.test.base"}) {
        const std::string name = stem;
        need(installed.contains("/system/framework/" + name + ".jar"),
             "full bootclasspath replacement required before ART invalidation");
        const auto boot = name == "core-oj" ? std::string("boot") : "boot-" + name;

        for (const char *arch : {"", "arm/", "arm64/"}) {
            for (const char *extension : {".art", ".oat", ".vdex", ".art.rel"}) {
                paths.push_back("/system/framework/" + std::string(arch) + boot + extension);
            }
        }
    }

    return paths;
}

std::vector<std::string> android_candidate_compiled_boot_paths(const Json &profile) {
    if (android_candidate_boot_cache_paths(profile).empty()) {
        return {};
    }

    if (android_candidate_api(profile) == 30) {
        return api30_framework_boot::paths(profile);
    }

    std::vector<std::string> result;

    for (const auto &path : android_candidate_boot_cache_paths(profile)) {
        // An earlier base compiles its replaced bootclasspath in place, under the one instruction
        // set directory of its ABI, and writes relocation metadata beside every image.
        if (path.starts_with("/system/framework/arm64/") && !path.ends_with(".art.rel")) {
            result.push_back(path);
        }
    }

    return result;
}

std::vector<std::string> android_candidate_boot_image_command(const Json &profile) {
    if (android_candidate_boot_cache_paths(profile).empty()) {
        return {};
    }

    if (android_candidate_api(profile) == 30) {
        return api30_framework_boot::command(
                profile, api30_framework_boot::instruction_sets(profile).back());
    }

    std::vector<std::string> args = {"/system/bin/dex2oat",
                                     "--image=/system/framework/arm64/boot.art",
                                     "--oat-file=/system/framework/arm64/boot.oat",
                                     "--oat-location=/system/framework/arm64/boot.oat",
                                     "--multi-image",
                                     "--instruction-set=arm64",
                                     "--instruction-set-variant=generic",
                                     "--instruction-set-features=default",
                                     "--compact-dex-level=fast",
                                     "--copy-dex-files=always",
                                     "--compiler-filter=speed",
                                     "--base=0x70000000",
                                     "--android-root=/system",
                                     "--runtime-arg",
                                     "-Xnorelocate",
                                     "--runtime-arg",
                                     "-Xms64m",
                                     "--runtime-arg",
                                     "-Xmx512m",
                                     "--compile-pic",
                                     "--no-inline-from=core-oj.jar",
                                     "--abort-on-hard-verifier-error",
                                     "--abort-on-soft-verifier-error"};

    for (const char *name :
         {"core-oj", "core-libart", "conscrypt", "okhttp", "bouncycastle", "apache-xml", "ext",
          "framework", "telephony-common", "voip-common", "ims-common",
          "android.hidl.base-V1.0-java", "android.hidl.manager-V1.0-java",
          "framework-oahl-backward-compatibility", "android.test.base"}) {
        const auto path = "/system/framework/" + std::string(name) + ".jar";
        args.push_back("--dex-file=" + path);
        args.push_back("--dex-location=" + path);
    }

    return args;
}

bool android_candidate_boot_compiled(const Json &profile, const Json &events) {
    if (android_candidate_api(profile) == 30) {
        return api30_framework_boot::compiled(profile, events);
    }

    if (!events.is_array()) {
        return false;
    }

    const auto expected = android_candidate_compiled_boot_paths(profile);

    if (expected.empty()) {
        return false;
    }

    const auto command = android_candidate_boot_image_command(profile);
    unsigned compiled = 0;

    for (const auto &event : events) {
        if (event.at("phase") == "boot-art-compiled") {
            if (compiled || event.at("files") != expected.size() ||
                event.at("command") != command) {
                return false;
            }

            ++compiled;
        }
    }

    return compiled == 1;
}

std::vector<std::string> android_candidate_boot_relocation_command(const Json &profile) {
    if (android_candidate_boot_cache_paths(profile).empty()) {
        return {};
    }

    if (android_candidate_api(profile) == 30) {
        return {};
    }

    return {"/system/bin/env",
            "ANDROID_ROOT=/system",
            "ANDROID_DATA=/system/framework/arm64",
            "/system/bin/patchoat",
            "--input-image-location=/system/framework/boot.art",
            "--output-image-relocation-directory=/system/framework/arm64",
            "--instruction-set=arm64",
            "--base-offset-delta=0x10000000"};
}

std::vector<std::vector<std::string>>
android_candidate_system_server_commands(const Json &profile) {
    const auto configured = profile.value("configure", Json::object())
                                    .value("systemServerClasspath", Json::array());

    if (configured.empty()) {
        return {};
    }

    need(android_candidate_api(profile) == 28,
         "API30 system server recipe requires verified classpath inputs");
    const Json expected =
            Json::array({"/system/framework/services.jar", "/system/framework/ethernet-service.jar",
                         "/system/framework/wifi-service.jar",
                         "/system/framework/com.android.location.provider.jar"});
    need(configured == expected, "registered ordered system server classpath required");
    std::set<std::string> installed;

    for (const auto &entry : profile.at("install")) {
        if (entry.value("type", std::string{}) == "file") {
            installed.insert(entry.at("target").get<std::string>());
        }
    }

    std::vector<std::vector<std::string>> commands;

    for (const auto &item : configured) {
        const auto path = item.get<std::string>();
        need(installed.contains(path), "source-built system server jar missing");
        const auto target = "/system/framework/oat/arm64/" +
                            std::filesystem::path(path).stem().string() + ".odex";
        commands.push_back(
                {"/system/bin/dex2oat",
                 "--dex-file=" + path,
                 "--dex-location=" + path,
                 "--oat-file=" + target,
                 "--oat-location=" + target,
                 "--instruction-set=arm64",
                 "--instruction-set-variant=generic",
                 "--instruction-set-features=default",
                 "--compiler-filter=speed",
                 "--compact-dex-level=fast",
                 "--copy-dex-files=always",
                 "--class-loader-context=&",
                 "--runtime-arg",
                 "-Xnorelocate",
                 "--runtime-arg",
                 "-Xms64m",
                 "--runtime-arg",
                 "-Xmx512m",
                 "--abort-on-hard-verifier-error",
                 "--compile-pic",
                 "--force-determinism",
                 "--no-inline-from=core-oj.jar",
                 "--app-image-file=" +
                         std::filesystem::path(target).replace_extension(".art").string(),
                 "--image-format=lz4"});
    }

    return commands;
}

void android_candidate_configure_properties(
        const Json &profile,
        const std::function<std::string(const std::vector<std::string> &)> &shell) {
    const auto properties =
            profile.value("configure", Json::object()).value("properties", Json::object());

    need(properties.is_object(), "profile properties must be an object");

    for (auto value = properties.begin(); value != properties.end(); ++value) {
        need(std::regex_match(value.key(), std::regex("[A-Za-z0-9_.-]+")) &&
                     value.value().is_string() &&
                     value.value().get<std::string>().find('\0') == std::string::npos,
             "profile property key/value invalid");
    }

    for (auto value = properties.begin(); value != properties.end(); ++value) {
        const auto expected = value.value().get<std::string>();

        if (shell({"getprop", value.key()}) == expected) {
            continue;
        }

        shell({"setprop", value.key(), expected});
        need(shell({"getprop", value.key()}) == expected,
             "profile property readback differs: " + value.key());
    }
}

std::vector<std::vector<std::string>> android_candidate_configure_settings(const Json &settings,
                                                                           bool late) {
    std::vector<std::vector<std::string>> commands;

    for (auto space = settings.begin(); space != settings.end(); ++space) {
        need((space.key() == "global" || space.key() == "secure" || space.key() == "system") &&
                     space.value().is_object(),
             "settings namespace");

        for (auto value = space.value().begin(); value != space.value().end(); ++value) {
            if (!value.value().is_string()) {
                throw VoyemuError("MACHINE_PREPARATION", "settings value");
            }

            if (late && !(space.key() == "global" &&
                          (value.key() == "device_name" || value.key() == "device_name_suffix"))) {
                continue;
            }

            commands.push_back({"settings", "put", space.key(), value.key(),
                                value.value().get<std::string>()});
        }
    }

    return commands;
}

// Configure writes all profile settings right after the settings service is up;
// OEM boot processes in the first ~15s after boot_completed then reset the global
// device_name family to its default through SettingsProvider, so it is re-applied
// late, immediately before the persist reboot, where the boot window has expired.
void android_candidate_home_reboot_checkpoints(unsigned api, bool has_home,
                                               const std::function<void()> &establish,
                                               const std::function<void()> &verify,
                                               const std::function<void()> &cold_boot) {
    if (api == 28 && has_home) {
        establish();
    }

    verify();
    cold_boot();

    if (api == 28) {
        verify();
    }
}

void android_candidate_first_oem_boot(
        const Json &profile,
        const std::function<std::string(const std::vector<std::string> &)> &shell,
        const std::function<void()> &reboot, const std::function<void()> &prepare_files) {
    if (prepare_files) {
        prepare_files();
    }

    android_candidate_configure_properties(profile, shell);
    const auto config = profile.value("configure", Json::object());

    if (!config.value("properties", Json::object()).empty() ||
        (prepare_files && !config.value("bootProperties", Json::object()).empty())) {
        shell({"sync"});
    }

    reboot();
}

std::string android_candidate_boot_properties(std::string_view source, const Json &values) {
    need(source.size() <= 1ULL << 20 && source.find('\0') == std::string_view::npos &&
                 values.is_object() && values.size() <= 7,
         "bounded boot property input required");
    const auto ime = values.find("ro.sys.multi_client_ime");
    const auto debug_ime = values.find("persist.debug.multi_client_ime");
    need((ime == values.end() && debug_ime == values.end()) ||
                 (ime != values.end() && debug_ime != values.end() && *ime == *debug_ime),
         "matching multi-client input method properties required");
    const std::set<std::string> allowed = {"ro.product.board",
                                           "ro.build.product_3rdparty",
                                           "ro.build.product",
                                           "ro.product.device",
                                           "ro.product.locale",
                                           "ro.qg.voice_vendor",
                                           "SpeechResc_init_state",
                                           "ro.qg.presentation",
                                           "ro.product.model",
                                           "ro.build.display.id",
                                           "ro.sys.multi_client_ime",
                                           "persist.debug.multi_client_ime",
                                           "persist.audio.matrix.parse",
                                           "persist.bluetooth.bluetooth_audio_hal.disabled",
                                           "ro.build.type"};

    for (auto it = values.begin(); it != values.end(); ++it) {
        if (it == ime || it == debug_ime) {
            need(it.value() == "com.voyah.multiclientinputmethod/.MultiClientInputMethod",
                 "expected the multi-client input method service");
            continue;
        }

        const bool display_identity = it.key() == "ro.product.model" ||
                                      it.key() == "ro.build.display.id";
        need(allowed.contains(it.key()) && it.value().is_string() &&
                     (it.key() != "ro.qg.voice_vendor" || it.value() == "speech_voicecloud") &&
                     (it.key() != "SpeechResc_init_state" || it.value() == "1") &&
                     (it.key() != "ro.qg.presentation" || it.value() == "VirtualDisplay") &&
                     (it.key() != "persist.audio.matrix.parse" || it.value() == "csv") &&
                     (it.key() != "ro.build.type" || it.value() == "user") &&
                     (it.key() != "persist.bluetooth.bluetooth_audio_hal.disabled" ||
                      it.value() == "true") &&
                     std::regex_match(it.value().get<std::string>(),
                                      std::regex(display_identity
                                                         ? "[A-Za-z0-9][A-Za-z0-9._+ -]{0,90}"
                                                         : "[A-Za-z0-9._-]{1,91}")),
             "OEM boot identity whitelist");
    }

    std::istringstream input{std::string(source)};
    std::string output;
    std::set<std::string> found;

    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        std::smatch property;

        if (std::regex_search(line, property, std::regex(R"(^\s*([^#\s=]+)\s*=)")) &&
            values.contains(property[1].str())) {
            const auto key = property[1].str();
            need(found.insert(key).second, "duplicate OEM boot property");
            line = key + "=" + values.at(key).get<std::string>();
        }

        output += line + "\n";
    }

    while (output.ends_with("\n\n")) {
        output.pop_back();
    }

    for (auto it = values.begin(); it != values.end(); ++it) {
        if (!found.contains(it.key())) {
            output += it.key() + "=" + it.value().get<std::string>() + "\n";
        }
    }

    return output;
}

std::string android_candidate_patch_sdk_elf(std::string input, const Json &recipe) {
    need(input.size() >= 64 && input.size() <= 16U << 20 && input.size() == recipe.at("bytes") &&
                 input.compare(0, 7,
                               "\x7f"
                               "ELF\x02\x01\x01",
                               7) == 0 &&
                 input[16] == 3 && input[17] == 0 && input[18] == 62 && input[19] == 0,
         "expected a bounded little-endian x86-64 SDK shared object");
    need(sha256_bytes(input) == recipe.at("inputSha256").get_ref<const std::string &>(),
         "SDK ELF input SHA-256 differs");
    const auto &edits = recipe.at("edits");
    need(edits.is_array() && !edits.empty() && edits.size() <= 16, "invalid SDK ELF edits");
    const auto binary = [](const Json &value) {
        need(value.is_string(), "invalid SDK ELF bytes");
        const auto &hex = value.get_ref<const std::string &>();
        need(!hex.empty() && hex.size() <= 128 && hex.size() % 2 == 0, "invalid SDK ELF bytes");
        std::string bytes;

        for (std::size_t index = 0; index < hex.size(); index += 2) {
            unsigned byte = 0;
            const auto first = hex.data() + index, last = first + 2;
            const auto result = std::from_chars(first, last, byte, 16);
            need(result.ec == std::errc{} && result.ptr == last, "invalid SDK ELF hex byte");
            bytes.push_back(static_cast<char>(byte));
        }

        return bytes;
    };
    std::size_t end = 64;

    for (const auto &edit : edits) {
        const auto &where = edit.at("offset");
        need(where.is_number_integer(), "SDK ELF edit offset must be an integer");
        const auto offset = where.get<std::uint64_t>();
        const auto expected = binary(edit.at("expected"));
        const auto replacement = binary(edit.at("replacement"));
        need(offset >= end && offset <= input.size() && expected.size() <= input.size() - offset &&
                     expected.size() == replacement.size(),
             "overlapping or out-of-range SDK ELF edit");
        need(input.compare(offset, expected.size(), expected) == 0,
             "SDK ELF input bytes differ at offset " + std::to_string(offset));
        input.replace(offset, expected.size(), replacement);
        end = offset + replacement.size();
    }

    need(sha256_bytes(input) == recipe.at("outputSha256").get_ref<const std::string &>(),
         "SDK ELF output SHA-256 differs");

    return input;
}

Json android_candidate_can_check(std::string_view reply, std::string_view boot) {
    need(std::regex_match(
                 std::string(boot),
                 std::regex("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}")),
         "complete cold CAN boot identity required");
    const auto observed = parse_can_observation(parse_android_provider_reply(std::string(reply)));
    need(observed.at("status") == "ready" && observed.at("boot_id") == boot,
         "cold CAN source must be ready in the current boot");

    for (const auto *name :
         {"vehicle_state.IVI_SOC_MODESET", "vehicle_state.HUM_VSP_FUNCTION_SW"}) {
        need(observed.at("values").contains(name), "cold CAN required state missing");
    }

    need(observed.at("history").at("gap").is_null() &&
                 !observed.at("history").at("has_more").get<bool>() &&
                 observed.at("events").empty(),
         "cold CAN baseline must be complete");

    return {{"id", "cli:content:can-observe"},
            {"passed", true},
            {"schema", 1},
            {"source", observed.at("source")},
            {"boot_id", observed.at("boot_id")},
            {"source_instance", observed.at("source_instance")},
            {"pid", observed.at("pid")},
            {"revision", observed.at("revision")},
            {"transport", observed.at("transport")},
            {"values", observed.at("values")}};
}
} // namespace voyemu

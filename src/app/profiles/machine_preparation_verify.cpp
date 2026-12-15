#include "machine_preparation_internal.hpp"
#include "original_navi_launch.hpp"
#include "profile_catalog.hpp"

// Verifies a prepared candidate by a cold boot, captures its frames and exports its images.
namespace voyemu {
using namespace machine_preparation_detail;
namespace {
void verify_qinggan09_can_feedback(Candidate &c, Json &checks) {
    Json observed;
    bool ready = false;
    const auto boot = c.shell({"cat", "/proc/sys/kernel/random/boot_id"});

    for (int attempt = 0; attempt < 10; ++attempt) {
        observed = parse_can_observation(parse_android_provider_reply(
                c.shell({"content", "call", "--uri", "content://com.voyemu.output.vehicle",
                         "--method", "observe", "--arg", R"({"schema":1})"})));

        if (observed.value("status", std::string()) == "ready" &&
            observed.value("boot_id", std::string()) == boot) {
            const auto &values = observed.at("values");
            ready = values.at("vehicle_state.IVI_SOC_MODESET").at("status") == "observed" &&
                    values.at("vehicle_state.HUM_VSP_FUNCTION_SW").at("status") == "observed";
        }

        if (ready) {
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    need(ready, "cold CAN model feedback unavailable");
    checks.push_back({{"id", "can-model-feedback"}, {"passed", true}, {"observation", observed}});
}

Json export_candidate_image(Candidate &c, const std::string &name,
                            const std::filesystem::path &destination, std::uint64_t reserve,
                            bool require_overlay = false) {
    need(!c.process.alive(), "cannot export live guest images");
    ensure_private_directory(destination / "android");
    std::filesystem::path source;

    for (const auto &file :
         {c.machine / (name + ".qcow2"), c.machine / name, c.machine / "base" / name}) {
        if (std::filesystem::is_regular_file(file)) {
            source = file;
            break;
        }
    }

    need(!source.empty() && (!require_overlay || source == c.machine / (name + ".qcow2")),
         "required guest image/overlay unavailable");
    ordinary(source);
    const auto chain = Json::parse(
            c.host(c.qemu_img, {"info", "--backing-chain", "--output=json", source.string()})
                    .output);
    need(chain.is_array() && chain.size() >= 1 && chain.size() <= 4,
         "bounded guest backing chain required");

    for (const auto &image : chain) {
        const std::filesystem::path file = image.at("filename").get<std::string>();
        ordinary(file);
        need(inside(file, c.machine), "guest image backing leaves owned candidate");

        if (image.contains("full-backing-filename")) {
            const std::filesystem::path backing =
                    image.at("full-backing-filename").get<std::string>();
            ordinary(backing);
            need(inside(backing, c.machine), "foreign guest backing image rejected");
        }
    }

    need(std::filesystem::space(destination).available >= reserve,
         "disk reserve before image export");
    const auto target = destination / "android" / name;
    need(!std::filesystem::exists(target), "fresh image export required");
    c.host(c.qemu_img, {"convert", "-O", "raw", "-S", "4096", source.string(), target.string()},
           300000);
    const auto info =
            Json::parse(c.host(c.qemu_img, {"info", "--output=json", target.string()}).output);
    need(info.at("format") == "raw" && !info.contains("backing-filename") &&
                 std::filesystem::file_size(target) > 0 &&
                 std::filesystem::file_size(target) <= 8ULL << 30,
         "portable RAW image required");
    ordinary(target);
    need(std::filesystem::hard_link_count(target) == 1, "unaliased exported RAW image required");
    const auto epoch = cache_file_identity(target);
    const auto bytes = std::filesystem::file_size(target);
    need(info.at("virtual-size") == bytes, "exported virtual extent differs");

    if (name == "cache.img") {
        std::array<char, 1082> header{};
        std::ifstream input(target, std::ios::binary);
        input.read(header.data(), header.size());
        need(input.gcount() == static_cast<std::streamsize>(header.size()),
             "exported cache header unavailable");
        validate_android_candidate_cache_image(std::string_view(header.data(), header.size()),
                                               bytes);
    }

    const auto sha = sha256_file(target);
    need(cache_file_identity(target) == epoch, "exported RAW image changed during verification");

    return {{"file", "android/" + name}, {"bytes", bytes}, {"sha256", sha}};
}
} // namespace

namespace machine_preparation_detail {
bool CandidateAvbConsole::rejected(const std::filesystem::path &log) {
    std::error_code error;
    const auto size = std::filesystem::file_size(log, error);

    if (error || size <= offset) {
        return false;
    }

    std::ifstream stream(log, std::ios::binary);
    stream.seekg(static_cast<std::streamoff>(offset));
    std::string bytes(std::min<std::uintmax_t>(size - offset, 256 * 1024), '\0');
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(stream.gcount()));
    offset += bytes.size();
    incomplete += bytes;
    std::size_t start = 0;

    for (;;) {
        const auto end = incomplete.find('\n', start);

        if (end == std::string::npos) {
            break;
        }

        std::string_view line(incomplete.data() + start, end - start);
        start = end + 1;

        if (!line.starts_with("[")) {
            continue;
        }

        if (line.find("] Linux version ") != std::string_view::npos) {
            stage = 0;
        } else if (line.find("] init: [libfs_avb]vbmeta digest mismatch") !=
                   std::string_view::npos) {
            stage = 1;
        } else if (stage == 1 && line.find("] init: [libfs_avb]VerifyVbmetaImages failed") !=
                                         std::string_view::npos) {
            stage = 2;
        } else if (stage == 2 &&
                   line.find("] init: InitFatalReboot: signal ") != std::string_view::npos) {
            return true;
        }
    }

    incomplete.erase(0, start);

    if (incomplete.size() > 4096) {
        incomplete.clear();
    }

    return false;
}

void record_cold_check(Json &checks, const std::string &id, const std::string &actual,
                       const std::string &expected) {
    checks.push_back({{"id", id},
                      {"expected", expected},
                      {"actual", actual},
                      {"passed", actual == expected}});
    need(actual == expected, "cold check failed: " + id);
}

void read_cold_artifact_file(
        const Installed &item, const std::string &target, Json &checks,
        const std::function<std::string(const std::vector<std::string> &)> &shell) {
    const auto output = shell({"sha256sum", target});

    record_cold_check(checks, "artifact:" + item.artifact + ":" + target, output.substr(0, 64),
                      item.sha256);

    if (!item.mode.empty()) {
        record_cold_check(checks, "mode:" + target, shell({"stat", "-c", "%a", target}),
                          item.mode.substr(1));
    }
}

void verify_cold_original_navi(Candidate &c, Json &checks, const std::string &boot) {
    Json report = {{"transport_rc", nullptr},
                   {"guest_rc", nullptr},
                   {"timeout", false},
                   {"snapshot", "unavailable"}};
    NaviAttempt attempt;
    const auto emulator = c.process.pid(), server = c.adb_server.pid();
    const auto binding = c.adb_binding;
    const auto nonce = c.token, avd = c.avd;
    auto deadline = c.deadline;
    bool observing = false, dispatched = false, lost = false;
    std::size_t remaining = 440 * 1024;
    auto fence = [&](bool ok) {
        lost = lost || !ok;
        need(!lost, "Navi identity differs");
    };
    auto owner = [&] {
        fence(emulator > 0 && server > 0 && c.process.pid() == emulator &&
              c.adb_server.pid() == server && c.process.alive() && c.adb_server.alive() &&
              binding.console == c.port && binding.owner == nonce &&
              c.adb_binding.server == binding.server && c.adb_binding.owner == nonce &&
              c.process.owns_tcp_listener(c.port) && c.process.owns_tcp_listener(c.port + 1) &&
              c.adb_server.owns_tcp_listener(binding.server) && c.token == nonce && c.avd == avd);
    };
    auto quiet = [&](std::vector<std::string> args, int timeout, std::size_t limit, bool mutation) {
        owner();
        ProcessSpec spec;
        spec.executable = c.adb;
        spec.directory = c.stage;
        spec.environment = android_owned_adb_sdk_environment(binding);

        for (const auto *key : {"TMPDIR", "TMP", "TEMP"}) {
            spec.environment[key] = c.stage.string();
        }

        spec.arguments = android_owned_adb_prefix(binding, true);
        spec.arguments.insert(spec.arguments.end(), {"-s", binding.serial()});
        spec.arguments.insert(spec.arguments.end(), args.begin(), args.end());
        const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now())
                        .count();
        need(left > 0, "Navi observation deadline exhausted");
        const int budget = observing ? static_cast<int>(std::min<std::int64_t>(timeout, left))
                                     : c.remaining(timeout);

        if (mutation) {
            need(!dispatched, "Navi already dispatched");
            dispatched = true;
        }

        if (observing) {
            limit = std::min(limit, remaining);
            need(limit > 0, "Navi observation limit exhausted");
            remaining -= limit;
        }

        const auto result = execute(spec, budget, limit);

        if (observing) {
            remaining += limit - result.output.size();
        }

        if (mutation) {
            report["transport_rc"] = result.exit_code;
            report["timeout"] = result.timed_out;
        }

        owner();
        need(((mutation && result.timed_out) || (Clock::now() < deadline && !result.timed_out)) &&
                     (args.front() == "shell" || result.exit_code == 0) &&
                     result.output.size() < limit,
             "Navi transport unavailable");

        return result;
    };
    auto console = [&] {
        const auto name = lines(quiet({"emu", "avd", "name"}, 1000, 4096, false).output);
        fence(!name.empty() && name.front() == avd);
    };
    auto run = [&](const std::string &script, bool mutation) {
        fence(android_boot_id_valid(boot));
        console();
        const auto frame = random_token();
        const auto cmd = windows_startup_command({"sh", "-c", script}, frame, nonce, boot,
                                                 mutation);
        const auto result = quiet({"shell", cmd},
                                  mutation    ? 60000
                                  : observing ? 1500
                                              : 10000,
                                  observing ? 400 * 1024 : 16 * 1024, mutation);

        if (mutation && result.timed_out) {
            attempt = navi_timeout_attempt(result, frame, nonce, boot);
        }

        try {
            const auto parsed = navi_frame(result, frame, nonce, boot);
            console();

            return parsed;
        } catch (const VoyemuError &error) {
            lost = lost || error.code() == "ANDROID_IDENTITY_MISMATCH";
            throw;
        }
    };

    try {
        navi_launch_once(run, checks, report, attempt);
    } catch (...) {
        observing = true;
        deadline = Clock::now() + std::chrono::seconds(5);
        // Observation and reporting are best effort: never replace the launch failure.
        const auto best_effort = [](auto &&op) noexcept {
            try {
                op();
            } catch (...) {
                return;
            }
        };

        best_effort([&] {
            navi_observe(run, report, attempt);
        });

        best_effort([&] {
            if (lost) {
                report = {{"transport_rc", report.at("transport_rc")},
                          {"guest_rc", nullptr},
                          {"timeout", report.at("timeout")},
                          {"reason", "identity_changed"},
                          {"snapshot", "unavailable"}};
            }

            report["outcome"] = !dispatched                       ? "not_attempted"
                                : report.at("guest_rc").is_null() ? "unknown"
                                                                  : "unconfirmed";
            write_private_json(c.stage / "failure-navi.json", report, 8192);
        });

        if (!dispatched) {
            throw VoyemuError("MACHINE_PREPARATION", "original Navi launch not attempted");
        }

        throw VoyemuError("MACHINE_PREPARATION", report.at("guest_rc").is_null()
                                                         ? "original Navi launch outcome unknown"
                                                         : "original Navi launch not confirmed");
    }
}

void verify_cold(Candidate &c, const Json &profile, const std::vector<Installed> &installed,
                 Json &checks) {
    const auto cold_boot_id = c.shell({"cat", "/proc/sys/kernel/random/boot_id"});
    auto equal = [&](const std::string &id, const std::string &actual,
                     const std::string &expected) {
        record_cold_check(checks, id, actual, expected);
    };

    equal("boot", c.shell({"getprop", "sys.boot_completed"}), "1");
    equal("api", c.shell({"getprop", "ro.build.version.sdk"}),
          std::to_string(android_candidate_api(profile)));
    equal("abi", c.shell({"getprop", "ro.product.cpu.abi"}),
          std::string(native_base_identity(profile.at("android")).abi));
    equal("selinux", c.shell({"getenforce"}), "Enforcing");

    if (profile_feature(profile, "ui_observer_root_accessibility")) {
        equal("ui-observer-root-uid", c.shell({"id", "-u"}), "0");
        equal("ui-observer-root-context", c.shell({"id", "-Z"}), "u:r:su:s0");
        equal("ui-observer-accessibility", c.shell({"service", "check", "accessibility"}),
              "Service accessibility: found");
        equal("ui-observer-accessibility-boot", c.shell({"cat", "/proc/sys/kernel/random/boot_id"}),
              cold_boot_id);
    }

    const auto additions = profile.at("android")
                                   .value("selinux_layer", Json::object())
                                   .value("additions", Json::array());

    // The early inputs seed the guest settings and start the CAN model at boot, so their labels,
    // readiness and CAN feedback hold after the cold boot; on the loop-backed vdh the devices
    // and the CAN feedback are checked as well.
    const auto has_addition = [&](const char *name) {
        return std::find(additions.begin(), additions.end(), name) != additions.end();
    };

    if (has_addition("can-early-loop") || has_addition("can-early-inputs")) {
        const std::vector<std::pair<std::string, std::string>> cold_files = {
                {"/system/bin/voyemu-early-inputs", "u:object_r:can_early_inputs_exec:s0"},
                {"/system/bin/voyemu-can-model", "u:object_r:can_simulator_exec:s0"},
                {"/system/etc/voyemu/can-model.fixture", "u:object_r:can_simulator_fixture:s0"},
                {"/system/etc/voyemu/qg-settings-guest.db", "u:object_r:can_early_input_file:s0"},
                {"/system/etc/voyemu/hybrid-nvram.img", "u:object_r:can_early_input_file:s0"}};

        for (const auto &[path, context] : cold_files) {
            const auto label = c.shell({"ls", "-Zd", path});
            need(std::regex_search(
                         label, std::regex(R"((?:^|\s))" + regex_escape(context) + R"((?:\s|$))")),
                 "cold SELinux label differs: " + path);
            equal("label:" + path, context, context);
        }

        // Without the loop-backed vdh the activation that completes the fixture comes from the
        // OEM UserCenter at run time, so the cold boot ends at the prepared database and the CAN
        // model, which waits for the completed fixture, is not running yet.
        equal("early-ready", c.shell({"getprop", "sys.voyemu.early.ready"}),
              has_addition("can-early-loop") ? "1" : "db");

        if (has_addition("can-early-loop")) {
            equal("can-simulator", c.shell({"getprop", "init.svc.can-simulator"}), "running");

            const std::vector<std::pair<std::string, std::string>> cold_devices = {
                    {"/dev/cis_can", "u:object_r:can_device:s0"},
                    {"/dev/block/vdh", "u:object_r:vdh_device:s0"}};

            verify_qinggan09_can_feedback(c, checks);

            for (const auto &[path, context] : cold_devices) {
                const auto label = c.shell({"ls", "-Zd", path});
                need(std::regex_search(label, std::regex(R"((?:^|\s))" + regex_escape(context) +
                                                         R"((?:\s|$))")),
                     "cold device label differs: " + path);
                equal("label:" + path, context, context);
            }
        }
    }

    // A mutable seed keeps no content hash, but its mode, owner and label survive the cold boot.
    for (const auto &entry : profile.at("install")) {
        if (entry.value("type", std::string{}) == "file" && entry.contains("context")) {
            const auto target = entry.at("target").get<std::string>();
            equal("metadata:" + target, guest_file_metadata(c, target),
                  android_candidate_file_metadata(entry));
        }
    }

    if (original_navi_requested(profile)) {
        const std::string root(navi_lib_root);
        std::set<std::string> expected{root};

        for (const auto &item : installed) {
            if (item.artifact == "native:original:Navi") {
                expected.insert(item.target);
                expected.insert(std::filesystem::path(item.target).parent_path().generic_string());
            }
        }

        const auto found = lines(c.shell({"find", root, "-print"}));
        need(expected.size() > 2 && found.size() == expected.size() &&
                     std::set<std::string>(found.begin(), found.end()) == expected,
             "cold Navi library inventory differs");

        for (const auto &path : expected) {
            const bool file = path.ends_with(".so");
            c.shell({"test", "!", "-L", path});
            c.shell({"test", file ? "-f" : "-d", path});
            equal((file ? "navi-file:" : "navi-directory:") + path, guest_file_metadata(c, path),
                  file ? "644 0:0 u:object_r:system_file:s0" : "755 0:0 u:object_r:system_file:s0");
        }
    }

    for (const auto &item : installed) {
        // verify_cold_selinux_files has read the SELinux files.
        if (item.mutable_seed || item.sha256.empty() || cold_selinux_file(item.target)) {
            continue;
        }

        std::string target = item.target;

        if (!item.package.empty()) {
            const auto result = lines(c.shell({"pm", "path", item.package}));
            need(result.size() == 1 && result[0].starts_with("package:/"),
                 "cold package topology differs");
            target = result[0].substr(8);
        }

        if (!item.package.empty() && item.target.starts_with("/system/priv-app/")) {
            equal("privileged-base:" + item.target,
                  c.shell({"sha256sum", item.target},
                          android_candidate_cold_command_timeout({"sha256sum", item.target}))
                          .substr(0, 64),
                  item.sha256);
            const auto parent = std::filesystem::path(item.target).parent_path().generic_string();
            equal("privileged-owner:" + item.target, c.shell({"stat", "-c", "%u:%g", item.target}),
                  "0:0");
            equal("privileged-parent-mode:" + parent, c.shell({"stat", "-c", "%a", parent}), "755");
            equal("privileged-parent-owner:" + parent, c.shell({"stat", "-c", "%u:%g", parent}),
                  "0:0");

            for (const auto &path : {parent, item.target}) {
                const auto label = c.shell({"ls", "-Zd", path});
                need(std::regex_search(label,
                                       std::regex(R"((?:^|\s)u:object_r:system_file:s0(?:\s|$))")),
                     "privileged APK SELinux label differs");
                equal("privileged-label:" + path, "u:object_r:system_file:s0",
                      "u:object_r:system_file:s0");
            }

            const auto dump = c.shell({"dumpsys", "package", item.package});
            write(c.stage / ("privileged-package-" + sha256_bytes(item.package).substr(0, 16) +
                             ".txt"),
                  dump);
            checks.push_back(android_candidate_privileged_apk_check(
                    {{"target", item.target}, {"package", item.package}}, item.package, target,
                    dump));

            if (original_navi_requested(profile) && item.artifact == "component:canbus") {
                const std::regex provider(
                        R"(\[com\.voyemu\.free731\.identity\]:\s*\n\s*Provider\{[^\n]*com\.qinggan\.canbus\.service/\.VinIdentityProvider\})");
                need(std::regex_search(dump, provider), "original Navi provider authority missing");
                checks.push_back({{"id", "provider:com.voyemu.free731.identity"},
                                  {"passed", true},
                                  {"package", item.package},
                                  {"class", "com.qinggan.canbus.service.VinIdentityProvider"},
                                  {"artifact_sha256", item.sha256}});
            }
        }

        read_cold_artifact_file(item, target, checks, [&](const auto &command) {
            return c.shell(command, android_candidate_cold_command_timeout(command));
        });
    }

    const auto config = profile.value("configure", Json::object());
    const auto settings = config.value("settings", Json::object());

    for (auto space = settings.begin(); space != settings.end(); ++space) {
        for (auto value = space.value().begin(); value != space.value().end(); ++value) {
            equal("setting:" + space.key() + ":" + value.key(),
                  c.shell({"settings", "get", space.key(), value.key()}),
                  value.value().get<std::string>());
        }
    }

    for (const auto &group : {"properties", "bootProperties"}) {
        const auto values = config.value(group, Json::object());

        for (auto value = values.begin(); value != values.end(); ++value) {
            equal("property:" + value.key(), c.shell({"getprop", value.key()}),
                  value.value().get<std::string>());
        }
    }

    persisted(c, profile, installed);
    const auto wanted_priorities =
            profile.value("verify", Json::object()).value("homePriorities", Json::object());

    if (!wanted_priorities.empty()) {
        const auto priorities =
                c.shell({"cmd", "package", "query-activities", "--brief", "--user", "0", "-a",
                         "android.intent.action.MAIN", "-c", "android.intent.category.HOME", "-p",
                         config.at("home").get<std::string>()});
        write(c.stage / "cold-home-priorities.txt", priorities);
        const bool passed = android_candidate_home_priorities_ready(wanted_priorities, priorities);
        checks.push_back(
                {{"id", "home-priorities"}, {"passed", passed}, {"expected", wanted_priorities}});
        need(passed, "original HOME activity priorities differ");
    }

    for (const auto &overlay : config.value("overlays", Json::array())) {
        need(c.shell({"cmd", "overlay", "list", "--user", "0"})
                             .find("[x] " + overlay.get<std::string>()) != std::string::npos,
             "overlay not enabled after cold boot");
    }

    const auto verify = profile.value("verify", Json::object());
    ProcessResult binder_probe{-1, {}, false};
    bool binder_attempted = false;
    try {
        c.wait(
                [&] {
                    c.identity();
                    binder_attempted = true;
                    c.host(c.adb,
                           {"-s", "emulator-" + std::to_string(c.port), "shell",
                            shell_line({"service", "list"})},
                           10000, &binder_probe);
                    const auto observed = android_candidate_binder_probe(
                            verify.value("services", Json::array()), binder_probe);
                    need(observed.at("ready").get<bool>(),
                         "missing Binder services: " + observed.at("missing").dump());

                    return true;
                },
                60000, "profile Binder services");
    } catch (...) {
        auto observed = android_candidate_binder_probe(verify.value("services", Json::array()),
                                                       binder_probe);
        observed["probe_attempted"] = binder_attempted;
        write_private_json(c.stage / "cold-services-failure.json", observed);
        throw;
    }

    c.wait(
            [&] {
                const auto windows = c.shell({"dumpsys", "window", "windows"}),
                           displays = c.shell({"dumpsys", "display"});
                const auto second = android_candidate_secondary_display_ready(profile, displays,
                                                                              windows);

                for (const auto &activity : verify.value("activities", Json::array())) {
                    const auto logical = activity.at("display").get<unsigned>();

                    if (logical > 1 || (logical && !second) ||
                        !visible(windows, activity.at("component").get<std::string>(),
                                 logical ? *second : 0)) {
                        return false;
                    }
                }

                return true;
            },
            60000, "profile activities");
    const auto services = c.shell({"service", "list"});

    for (const auto &name : verify.value("services", Json::array())) {
        const bool ready = std::regex_search(
                services, std::regex("(?:^|\\n)\\s*\\d+\\s+" +
                                     regex_escape(name.get<std::string>()) + ":\\s*\\["));
        checks.push_back({{"id", "service:" + name.get<std::string>()}, {"passed", ready}});
        need(ready, "cold service missing: " + name.get<std::string>());
    }

    const auto windows = c.shell({"dumpsys", "window", "windows"}),
               displays = c.shell({"dumpsys", "display"});
    write(c.stage / "cold-windows.txt", windows);
    write(c.stage / "cold-displays.txt", displays);
    write(c.stage / "cold-services.txt", services);
    const auto second = android_candidate_secondary_display_ready(profile, displays, windows);
    // The multimedia screens; the provider numbers a rear screen on its own, see RearScreen.
    const auto screens = android_screens(profile.at("displays"));
    const auto multimedia = std::min<std::size_t>(screens.size(), 2);
    need(multimedia == 1 || second.has_value(), "cold secondary display/Home not ready");
    const auto display_id = [&second](unsigned logical) {
        if (logical == 0) {
            return 0U;
        }

        if (!second) {
            throw VoyemuError(need.code, "cold secondary display/Home not ready");
        }

        return *second;
    };

    for (unsigned logical = 0; logical < multimedia; ++logical) {
        const auto actual = display_id(logical);
        const auto &wanted = screens.at(logical);
        bool matched = false;
        std::size_t at = 0;

        while (at < displays.size()) {
            auto next = displays.find("DisplayInfo{", at + 1);
            const auto block = displays.substr(at, next == std::string::npos ? std::string::npos
                                                                             : next - at);
            const auto width = std::to_string(wanted.width), height = std::to_string(wanted.height),
                       density = std::to_string(wanted.density);

            if (std::regex_search(block, std::regex("(?:mDisplayId|displayId)[ =]+" +
                                                    std::to_string(actual) + "(?:\\D|$)")) &&
                std::regex_search(block, std::regex("(?:real |logicalWidth=)?" + width +
                                                    "(?: x |,? logicalHeight=)" + height)) &&
                std::regex_search(block, std::regex("(?:density |logicalDensityDpi=)" + density +
                                                    "(?:\\D|$)"))) {
                matched = true;
            }

            if (next == std::string::npos) {
                break;
            }

            at = next;
        }

        checks.push_back({{"id", "display:" + std::to_string(logical)},
                          {"actual_display", actual},
                          {"passed", matched}});
        need(matched, "cold display dimensions/density differ");
    }

    for (const auto &activity : verify.value("activities", Json::array())) {
        const auto logical = activity.at("display").get<unsigned>();
        need(logical <= 1, "registered logical display required");
        const auto actual = display_id(logical);
        const bool ready = visible(windows, activity.at("component").get<std::string>(), actual);
        checks.push_back({{"id", "activity:" + activity.at("component").get<std::string>()},
                          {"display", actual},
                          {"passed", ready}});
        need(ready, "cold activity not visible on expected display");
    }

    if (verify.contains("windows")) {
        const auto declared = verify.at("windows");
        const auto observed = blocks(windows);

        for (const auto &group : {"required", "optional"}) {
            const auto rules = declared.value(group, Json::object());

            for (auto title = rules.begin(); title != rules.end(); ++title) {
                std::vector<unsigned> found;

                for (const auto &block : observed) {
                    std::smatch header, id;

                    if (std::regex_search(
                                block, header,
                                std::regex(
                                        R"((?:^|\n)\s*Window #\d+ Window\{\S+ u\d+ (.*?)\}:)")) &&
                        header[1].str() == title.key() &&
                        block.find(declared.at("package").get<std::string>() + " ") !=
                                std::string::npos &&
                        std::regex_search(block, id, std::regex(R"(mDisplayId=(\d+))"))) {
                        found.push_back(static_cast<unsigned>(std::stoul(id[1].str())));
                    }
                }

                const auto logical = title.value().get<unsigned>();
                need(logical <= 1, "window display role");
                const auto actual = display_id(logical);
                const bool passed = (found.empty() && std::string(group) == "optional") ||
                                    (found.size() == 1 && found[0] == actual);
                checks.push_back({{"id", "window:" + title.key()}, {"passed", passed}});
                need(passed, "cold OEM window routing failed: " + title.key());
            }
        }
    }

    for (const auto &component : verify.value("bindings", Json::array())) {
        const auto name = component.get<std::string>();
        c.wait(
                [&] {
                    return binding_ready(c.shell({"dumpsys", "activity", "services", name}), name);
                },
                60000, "active service binding");
        checks.push_back({{"id", "binding:" + name}, {"passed", true}});
    }

    const auto usage = c.shell({"content"});
    need(usage.find("usage: adb shell content [subcommand] [options]") != std::string::npos,
         "cold content entrypoint unavailable");
    checks.push_back({{"id", "cli:content:entrypoint"}, {"passed", true}});
    const auto observer = android_candidate_vehicle_observer_policy(profile);

    if (!observer.at("supported").get<bool>()) {
        checks.push_back(observer);
    } else {
        const Json can_query = {{"schema", 1},
                                {"states", Json::array({"IVI_SOC_MODESET", "HUM_VSP_FUNCTION_SW"})},
                                {"limit", 1}};
        c.wait(
                [&] {
                    const auto boot = c.shell({"cat", "/proc/sys/kernel/random/boot_id"});
                    const auto response = c.shell(
                            {"content", "call", "--uri", "content://com.voyemu.output.vehicle",
                             "--method", "observe", "--arg", can_query.dump()});
                    const auto proof = android_candidate_can_check(response, boot);
                    need(c.shell({"cat", "/proc/sys/kernel/random/boot_id"}) == boot,
                         "cold CAN check crossed guest boot");
                    checks.push_back(proof);

                    return true;
                },
                30000, "content CLI read-only CAN proof");
    }
}

Json capture_candidate_frames(Candidate &c, const Json &profile) {
    c.identity();
    const auto boot = c.shell({"cat", "/proc/sys/kernel/random/boot_id"});
    const auto windows = c.shell({"dumpsys", "window", "windows"}),
               displays = c.shell({"dumpsys", "display"});
    const auto second = android_candidate_secondary_display_ready(profile, displays, windows);
    need(second.has_value(), "secondary window/display must remain ready for native capture");
    const auto os_root = std::getenv(std::string(os::sdk_discovery_root_variable).c_str());
    const auto registration = sdk_registration_directory(os_root ? os_root : "",
                                                         c.stage / "emulator-home");
    const auto grpc = c.port + 30000;
    std::optional<media::Connection> connection;
    ensure_private_directory(c.stage / "sdk-metadata");
    c.wait(
            [&] {
                c.identity();

                need(c.process.owns_tcp_listener(grpc), "owned SDK gRPC listener is not ready");

                const auto found =
                        sdk_discovery(c.stage / ("emulator-" + std::to_string(c.boots) + ".log"),
                                      registration, static_cast<unsigned>(c.process.pid()), false,
                                      SdkAdvertisementWindow::startup);
                need(found.has_value(), "owned SDK startup advertisement is not ready");

                const auto copied =
                        import_sdk_descriptor(*found, c.stage / "sdk-metadata" / found->filename(),
                                              static_cast<unsigned>(c.process.pid()), c.port, grpc);

                need(copied.has_value(), "owned SDK discovery descriptor is not ready");

                const auto record = c.stage / "media-connection.json";
                write_private_json(record, {{"schema", 1},
                                            {"session_id", c.token},
                                            {"vm_pid", c.process.pid()},
                                            {"discovery", copied->string()},
                                            {"grpc_port", grpc},
                                            {"serial_port", c.port}});
                connection = media::read_connection(record, c.token);

                return true;
            },
            30000, "owned authenticated SDK native-frame endpoint");
    const auto screens = profile_screens(profile.at("displays"));
    Json frames = Json::array();

    for (unsigned logical = 0; logical < 2; ++logical) {
        c.identity();
        need(c.process.owns_tcp_listener(grpc), "owned SDK frame endpoint disappeared");
        const auto &declared = screens.at(logical);
        const auto frame = media::capture_image(
                connection.value(), {logical, declared.width, declared.height}, c.remaining(10000));
        need(frame.display == logical && frame.width == declared.width &&
                     frame.height == declared.height,
             "SDK native frame dimensions differ; scaling forbidden");
        const auto bytes = output::png_frame(frame.pixels(), frame.width, frame.height);
        need(!bytes.empty() && bytes.size() <= 16ULL << 20, "bounded complete native PNG required");
        const auto name = "screen-" + std::to_string(logical) + ".png";
        output::write_artifact(c.stage / name, bytes);
        frames.push_back({{"file", name},
                          {"bytes", bytes.size()},
                          {"sha256", sha256_bytes({reinterpret_cast<const char *>(bytes.data()),
                                                   bytes.size()})},
                          {"width", frame.width},
                          {"height", frame.height},
                          {"sdk_display", logical},
                          {"android_display", logical ? second.value() : 0},
                          {"sequence", frame.sequence},
                          {"timestamp_us", frame.timestamp_us},
                          {"source", "owned-SDK-getScreenshot"}});
        c.identity();
    }

    need(c.shell({"cat", "/proc/sys/kernel/random/boot_id"}) == boot,
         "native frame pair crossed guest boot");
    need(android_candidate_secondary_display_ready(profile, c.shell({"dumpsys", "display"}),
                                                   c.shell({"dumpsys", "window", "windows"})) ==
                 second,
         "secondary routing changed during native frame pair");
    c.events.push_back(
            {{"phase", "native-frames-captured"}, {"frames", 2}, {"same_guest_boot", true}});

    return frames;
}

std::string avd_config(const Json &profile, const std::filesystem::path &base,
                       const std::string &avd) {
    const auto emulator = profile.at("emulator");
    const auto screens = android_screens(profile.at("displays"));
    const auto abi = android_guest_abi(profile);
    std::map<std::string, std::string> values = {
            {"AvdId", avd},
            {"avd.ini.displayname", "Voyemu preparation"},
            {"image.sysdir.1",
             base.string() + std::string(1, std::filesystem::path::preferred_separator)},
            {"abi.type", std::string(abi)},
            {"tag.id", "default"},
            {"hw.cpu.arch", std::string(android_avd_cpu_arch(abi))},
            {"hw.ramSize", std::to_string(emulator.value("memory", 4096U))},
            {"hw.gpu.enabled", "yes"},
            {"hw.gpu.mode", emulator.value("gpuMode", std::string("auto"))},
            {"disk.dataPartition.size", "6G"},
            {"fastboot.forceColdBoot", "yes"},
            {"fastboot.forceFastBoot", "no"},
            {"hw.multi_display_window", "false"},
            {"hw.hotplug_multi_display", "false"}};

    passion_camera_config(profile, values);

    // Each Android screen is an emulator display; the others belong to QNX.
    add_avd_screens(values, screens, -1);

    std::string out;

    for (const auto &[key, value] : values) {
        need(value.find_first_of("\r\n\0", 0, 3) == std::string::npos, "AVD config control byte");
        out += key + "=" + value + "\n";
    }

    out += android_candidate_cpu_config(profile);

    return out;
}

void base_features(const std::filesystem::path &file, const Json &features) {
    auto original = text(file);
    auto list = lines(original);

    for (auto it = features.begin(); it != features.end(); ++it) {
        need(std::regex_match(it.key(), std::regex("[A-Za-z0-9_]+")) &&
                     (it.value() == "on" || it.value() == "off"),
             "registered Android feature selector");
        const auto prefix = it.key() + " =";
        bool found = false;

        for (auto &line : list) {
            if (line.starts_with(prefix)) {
                need(!found, "duplicate base feature");
                line = prefix + " " + it.value().get<std::string>();
                found = true;
            }
        }

        if (!found) {
            list.push_back(prefix + " " + it.value().get<std::string>());
        }
    }

    std::string out;

    for (const auto &line : list) {
        if (!line.empty()) {
            out += line + "\n";
        }
    }

    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream << out;
    stream.close();
    need(bool(stream), "private base feature write");
}

// Give the helper only the clean SDK's verified system extent inside the stopped candidate.
void prepare_api30_root_layout(Candidate &c, const CleanBasePartition &system,
                               const std::string &image_pin, const std::string &label,
                               std::uint64_t reserve, int timeout_ms) {
    need(c.boots == 0 && !c.process.alive() && !c.adb_server.alive(),
         "root layout requires unbooted stopped candidate");
    const auto image = c.machine / "base/system.img";
    ordinary(image);
    need(inside(image, c.stage) && std::filesystem::is_regular_file(image) &&
                 std::filesystem::hard_link_count(image) == 1,
         "private unaliased system image required");
    auto no_holders = [&] {
        android_candidate_require_unused_root_image(image);
    };
    no_holders();
    const auto before = read_lp_partition(image, image_pin, "system");
    need(before.offset == system.offset && before.bytes == system.bytes,
         "API30 system extent differs from the clean SDK pin");
    const auto helper =
            install_e2fs_helper(c.root, embedded_toolchain_manifest().at("e2fsprogs").at("helpers"),
                                "api30-root-layout", false, reserve);
    no_holders();
    read_lp_partition(image, image_pin, "system");
    c.host(helper,
           {image.string(), image_pin, std::to_string(before.offset), std::to_string(before.bytes),
            label},
           timeout_ms, nullptr, "api30-root-layout.log");
    no_holders();
    const auto after_pin = sha256_file(image);
    const auto after = read_lp_partition(image, after_pin, "system");
    need(after.offset == before.offset && after.bytes == before.bytes &&
                 after.metadata_sha256 == before.metadata_sha256,
         "root layout changed LP metadata");
    c.events.push_back({{"phase", "api30-root-layout"},
                        {"source_image_sha256", image_pin},
                        {"image_sha256", after_pin},
                        {"label", label},
                        {"outside_partition_unchanged", true}});
}

Json export_images(Candidate &c, const std::filesystem::path &destination, std::uint64_t reserve) {
    Json images = Json::object();

    for (const auto *name :
         {"system.img", "vendor.img", "userdata-qemu.img", "encryptionkey.img", "cache.img"}) {
        images[name] = export_candidate_image(c, name, destination, reserve);
    }

    return images;
}
} // namespace machine_preparation_detail
} // namespace voyemu

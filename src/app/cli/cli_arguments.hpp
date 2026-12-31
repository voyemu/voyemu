#pragma once
#include "check.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "host_payload.hpp"
#include "machine_path.hpp"
#include "machine_snapshot.hpp"
#include "os/fs.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "profile_catalog.hpp"
#include "profile_runtime.hpp"
#include "progress.hpp"
#include "project_files.hpp"
#include <charconv>
#include <cstdlib>
#include <set>
namespace voyemu::cli {
struct Arguments {
    // Empty until a positional profile, a machine path or the internal --profile names one.
    std::string command = "help", profile;
    std::filesystem::path root, session, request_file, machine_path, build_destination, reuse_qnx,
            reuse_qnx_source;
    std::string ownership_id, refresh_session, reuse_qnx_sha256, build_target;
    // The explicit input of build and export: an OTA archive path, a fetch kit or library
    // directory, or a vehicle selector (adb, SERIAL, IP:PORT).
    std::string source;
    // The output root of export; the portable kit lands in <output>/<profile>.
    std::filesystem::path export_output;
    // Normalized at the end of parse; a positional machine directory, a build destination or the
    // internal --machine selects it.
    voyemu::MachineIdentity machine;
    // Physical launch identity is independent of permission to select a new execution scope.
    std::optional<MachinePathPin> launch_pin;
    bool refresh_host = false, profile_explicit = false, private_start = false;
    bool exclusive = false, offline = false, verbose = false;
    // build --force: the build updates an existing machine instead of refusing it.
    bool force_existing = false;
    std::string token, language, snapshot_name;
    std::vector<std::filesystem::path> providers;
    voyemu::Json values = voyemu::Json::object();
    std::optional<unsigned> seconds;
    bool cluster = false, cluster_explicit = false, multimedia = true, multimedia_explicit = false,
         resume = false, background = false;
    bool network = false, network_explicit = false;
    bool microphone = false, microphone_explicit = false;
};

// Reusing a session never reconfigures it. Older supervisors do not report the
// policy, so they cannot confirm an explicit network choice either.
inline void check_live_network(const Arguments &args, const Json &status) {
    if (args.network_explicit && status.value("network", Json(nullptr)) != Json(args.network)) {
        throw LocalizedError("MACHINE_SCOPE", "error.network_differs");
    }
}

// A path the user passes in an option: a leading ~/ starts at the home directory, a relative path
// starts at the current directory, and links resolve, so later checks see the real absolute path.
inline std::filesystem::path user_path(const std::string &value, bool preserve_directory = false) {
    std::filesystem::path path = path_from_utf8(value);

    if (value.starts_with("~/")) {
        const auto home = os::home_directory();

        if (home.empty() || !home.is_absolute()) {
            throw LocalizedError("USER_HOME", "error.user_home");
        }

        path = std::filesystem::path(home) / path_from_utf8(value.substr(2));
    }

    auto absolute = std::filesystem::absolute(path);

    if (preserve_directory && std::filesystem::is_directory(absolute)) {
        absolute = absolute.lexically_normal();

        if (!absolute.has_filename() && absolute.has_relative_path()) {
            absolute = absolute.parent_path();
        }

        return absolute;
    }

    return std::filesystem::weakly_canonical(absolute);
}

inline bool local_state(const std::filesystem::path &root) {
    const auto local = root / ".local";

    return std::filesystem::is_directory(std::filesystem::symlink_status(local)) &&
           (std::filesystem::is_directory(std::filesystem::symlink_status(local / "machines")) ||
            std::filesystem::is_directory(std::filesystem::symlink_status(local / "toolchains")) ||
            std::filesystem::is_directory(std::filesystem::symlink_status(local / "work")));
}

inline std::filesystem::path macos_installation_root() {
    const auto home = os::canonical_home_directory();

    if (home.empty()) {
        const auto configured = os::home_directory();

        if (!configured.empty() && !configured.is_absolute()) {
            throw LocalizedError("USER_HOME", "error.user_home");
        }

        return {};
    }

    // A detached launcher cannot populate an installation from its embedded files.
    const auto root = home / "Library/Application Support/Voyemu";

    if (os::linked_ancestor(root) ||
        !std::filesystem::is_directory(std::filesystem::symlink_status(root / "profiles")) ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(host_program(root)))) {
        return {};
    }

    return root;
}

inline constexpr std::string_view language_prefix = "--lang=";

// Error routing needs the command even when validation of a global option fails.
inline std::string_view invoked_command(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];

        if (!argument.starts_with(language_prefix)) {
            return argument;
        }
    }

    return "help";
}

inline Arguments parse(int argc, char **argv, const std::filesystem::path &executable) {
    Arguments result;

    result.command = invoked_command(argc, argv);
    std::string machine;
    // The global --lang may appear anywhere; the remaining arguments keep their positions.
    std::vector<char *> kept;

    for (int i = 0; i < argc; ++i) {
        const std::string_view argument = argv[i];

        if (i == 0 || !argument.starts_with(language_prefix)) {
            kept.push_back(argv[i]);
            continue;
        }

        if (!result.language.empty()) {
            throw LocalizedError("CLI_ARGUMENT", "error.duplicate_option", {{"option", "--lang"}});
        }

        result.language = argument.substr(language_prefix.size());

        if (!language_option(result.language)) {
            throw LocalizedError("CLI_ARGUMENT", "error.lang_value");
        }
    }

    argc = static_cast<int>(kept.size());
    argv = kept.data();

    if (result.command == "_start") {
        result.private_start = true;
        result.command = "start";
    }

    const bool snapshot_command = result.command == "machine";
    int first_option = 2;

    if (snapshot_command) {
        if (argc < 3 ||
            (std::string_view(argv[2]) != "snapshot" && std::string_view(argv[2]) != "restore")) {
            throw LocalizedError("CLI_COMMAND", "error.machine_subcommand");
        }

        result.command = argv[2];
        first_option = 3;
    }

    const std::set<std::string> commands{
            "help",  "--help", "--version", "test",   "list", "fetch", "export", "deps",
            "build", "check",  "restart",   "status", "stop", "patch", "start",  "_supervise"};

    // The removed fetch accepts any arguments without validating them, so every legacy spelling
    // reaches the same replacement notice in main and nothing is imported or built.
    if (result.command == "fetch") {
        return result;
    }

    if (!snapshot_command && !commands.contains(result.command)) {
        throw LocalizedError("CLI_COMMAND", "error.unknown_command", {{"command", result.command}});
    }

    if (result.command == "build") {
        result.cluster = true;
    }

    const bool launch = result.command == "start" || result.command == "restart" ||
                        result.command == "_supervise";
    result.network = launch;
    const bool internal = result.private_start || result.command == "_supervise";
    const bool lifecycle = snapshot_command || result.command == "start" ||
                           result.command == "restart" || result.command == "status" ||
                           result.command == "stop" || result.command == "check" ||
                           result.command == "patch";
    const bool preparation = result.command == "deps" || result.command == "build" ||
                             result.command == "export";
    std::set<std::string> seen;

    const auto yes_no = [](std::string_view option, const char *error) {
        const auto value = option.substr(option.find('=') + 1);

        if (value != "yes" && value != "no") {
            throw LocalizedError("CLI_ARGUMENT", error);
        }

        return value == "yes";
    };

    for (int i = first_option; i < argc; ++i) {
        std::string option = argv[i];
        auto next = [&]() {
            if (++i >= argc) {
                throw LocalizedError("CLI_ARGUMENT", "error.missing_value", {{"option", option}});
            }

            const auto value = std::string(argv[i]);

            if (value.empty()) {
                throw LocalizedError("CLI_ARGUMENT", "error.empty_value", {{"option", option}});
            }

            return value;
        };

        if (option.starts_with("--")) {
            const auto key = option.substr(0, option.find('='));

            if (!seen.insert(key).second && key != "--provider") {
                throw LocalizedError("CLI_ARGUMENT", "error.duplicate_option", {{"option", key}});
            }
        }

        if (!internal) {
            if (option == "--root" && result.command != "test") {
                throw LocalizedError("CLI_ARGUMENT", "error.root_internal");
            }

            if (option == "--profile" || option == "--machine") {
                throw LocalizedError("CLI_ARGUMENT", "error.positional_selection");
            }

            if (option == "--with-cluster" || option == "--no-cluster") {
                throw LocalizedError("CLI_ARGUMENT", "error.cluster_syntax");
            }

            if (option == "--session" || option == "--token" || option == "--exclusive" ||
                option == "--ownership-id" || option == "--refresh-host" ||
                option == "--refresh-session") {
                throw LocalizedError("CLI_ARGUMENT", "error.internal_option", {{"option", option}});
            }
        }

        if (snapshot_command) {
            if (option == "--name") {
                result.snapshot_name = next();
            } else if (!option.starts_with("-") && result.machine_path.empty()) {
                result.machine_path = path_from_utf8(option);
            } else {
                throw LocalizedError("CLI_ARGUMENT", "error.unknown_option", {{"option", option}});
            }

            continue;
        }

        if (option.starts_with("--source=")) {
            if (result.command != "build" && result.command != "export") {
                throw LocalizedError("CLI_ARGUMENT", "error.source_scope");
            }

            const auto source = option.substr(9);

            if (source.empty()) {
                throw LocalizedError("CLI_ARGUMENT", "error.source_value");
            }

            result.source = source;

            continue;
        }

        if (option.starts_with("--output=")) {
            if (result.command != "export") {
                throw LocalizedError("CLI_ARGUMENT", "error.output_scope");
            }

            const auto value = option.substr(9);

            if (value.empty()) {
                throw LocalizedError("CLI_ARGUMENT", "error.empty_value", {{"option", "--output"}});
            }

            result.export_output = user_path(value, true);

            continue;
        }

        if (result.command == "build" && result.profile_explicit && !option.starts_with("-")) {
            if (option.empty() || !result.build_destination.empty()) {
                throw LocalizedError("CLI_ARGUMENT", "error.one_destination",
                                     {{"command", result.command}});
            }

            result.build_destination = path_from_utf8(option);
            continue;
        }

        if (option.starts_with("--target=")) {
            const auto target = option.substr(9);

            if (result.command != "deps" && result.command != "build") {
                throw LocalizedError("CLI_ARGUMENT", "error.target_scope");
            }

            if (!voyemu::valid_profile_name(target)) {
                throw LocalizedError("CLI_ARGUMENT", "error.target_name", {{"target", target}});
            }

            result.build_target = target;
            continue;
        }

        if (!option.starts_with("-") && lifecycle) {
            if (!result.machine_path.empty()) {
                throw LocalizedError("MACHINE_PATH", "error.one_machine");
            }

            result.machine_path = path_from_utf8(option);
        } else if (!option.starts_with("-") && preparation) {
            if (result.profile_explicit) {
                throw LocalizedError("CLI_ARGUMENT", "error.one_profile");
            }

            result.profile = option;
            result.profile_explicit = true;
        } else if (option == "--provider") {
            if (result.providers.size() >= 4) {
                throw VoyemuError("PROVIDER_ARGUMENT", "invalid provider argument");
            }

            result.providers.push_back(user_path(next()));
        } else if (option == "--reuse-qnx-source") {
            result.reuse_qnx_source = user_path(next());
        } else if (option == "--reuse-qnx") {
            result.reuse_qnx = user_path(next());
        } else if (option == "--reuse-qnx-sha256") {
            result.reuse_qnx_sha256 = next();
        } else if (option == "--serial") {
            // The device selector moved into --source; no command keeps --serial.
            throw LocalizedError("CLI_ARGUMENT", "error.serial_removed");
        } else if (option == "--verbose") {
            result.verbose = true;
        } else if (option == "--offline") {
            result.offline = true;
        } else if (option == "--force" && result.command == "build") {
            result.force_existing = true;
        } else if (option == "--background") {
            result.background = true;
        } else if (option == "--request") {
            const auto value = next();
            result.request_file = value == "-" ? std::filesystem::path(value) : user_path(value);
        } else if (option == "--exclusive") {
            result.exclusive = true;
        } else if (option == "--refresh-host") {
            result.refresh_host = true;
        } else if (option == "--refresh-session") {
            result.refresh_session = next();
        } else if (option == "--ownership-id") {
            result.ownership_id = next();
        } else if (option == "--resume") {
            result.resume = true;
        } else if (option == "--root") {
            result.root = path_from_utf8(next());
        } else if (option == "--machine") {
            if (!machine.empty()) {
                throw VoyemuError("CLI_ARGUMENT", "duplicate --machine");
            }

            machine = next();
        } else if (option == "--profile") {
            result.profile = next();
            result.profile_explicit = true;
        } else if (option == "--session") {
            result.session = path_from_utf8(next());
        } else if (option == "--token") {
            result.token = next();
        } else if (option == "--seconds") {
            auto text = next();
            unsigned value = 0;
            auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);

            if (error != std::errc{} || end != text.data() + text.size() || value < 1 ||
                value > 3600) {
                throw LocalizedError("QNX_BOUND", "error.seconds_range");
            }

            result.seconds = value;
        } else if (option.starts_with("--cluster=") || option.starts_with("--multimedia=")) {
            const auto equal = option.find('=');
            const auto value = option.substr(equal + 1);

            if (value != "on" && value != "off") {
                throw LocalizedError("CLI_ARGUMENT", "error.on_off",
                                     {{"option", option.substr(0, equal)}});
            }

            if (option.starts_with("--cluster=")) {
                result.cluster = value == "on";
                result.cluster_explicit = true;
            } else {
                result.multimedia = value == "on";
                result.multimedia_explicit = true;
            }
        } else if (option.starts_with("--network=")) {
            result.network = yes_no(option, "error.network_value");
            result.network_explicit = true;
        } else if (option.starts_with("--microphone=")) {
            result.microphone = yes_no(option, "error.microphone_value");
            result.microphone_explicit = true;
        } else if (option == "--with-cluster" || option == "--no-cluster") {
            result.cluster = option == "--with-cluster";
            result.cluster_explicit = true;
        } else if (option == "--values") {
            result.values = voyemu::Json::parse(next(), nullptr, false);

            if (result.values.is_discarded() || !result.values.is_object()) {
                throw LocalizedError("CLI_ARGUMENT", "error.values_object");
            }
        } else {
            throw LocalizedError("CLI_ARGUMENT", "error.unknown_option", {{"option", option}});
        }
    }

    if (snapshot_command && !voyemu::valid_machine_snapshot_name(result.snapshot_name)) {
        throw LocalizedError("CLI_ARGUMENT", "error.snapshot_name");
    }

    if (result.verbose && !preparation && result.command != "start" &&
        result.command != "restart") {
        throw LocalizedError("CLI_ARGUMENT", "error.verbose_scope");
    }

    if (!internal && lifecycle && result.machine_path.empty()) {
        throw LocalizedError("MACHINE_PATH", "error.machine_required",
                             {{"command", result.command}});
    }

    if (!internal && preparation && result.command != "deps" && !result.profile_explicit) {
        throw LocalizedError("PROFILE_NAME", "error.profile_required",
                             {{"command", result.command}});
    }

    if ((result.cluster_explicit || result.multimedia_explicit) && !launch &&
        result.command != "build") {
        throw LocalizedError("CLI_ARGUMENT", "error.subsystem_scope");
    }

    if ((result.background || result.seconds) && !launch) {
        throw LocalizedError("CLI_ARGUMENT", "error.launch_scope");
    }

    if (result.network_explicit && !launch) {
        throw LocalizedError("CLI_ARGUMENT", "error.network_scope");
    }

    if (result.microphone_explicit && !launch) {
        throw LocalizedError("CLI_ARGUMENT", "error.microphone_scope");
    }

    if (result.multimedia_explicit && !result.multimedia && result.cluster_explicit &&
        !result.cluster) {
        throw LocalizedError("CLI_ARGUMENT", "error.both_off");
    }

    if (seen.contains("--values") && result.command != "patch") {
        throw LocalizedError("CLI_ARGUMENT", "error.values_scope");
    }

    if (result.command == "patch" && !seen.contains("--values")) {
        throw LocalizedError("CLI_ARGUMENT", "error.patch_values");
    }

    if (!result.machine_path.empty()) {
        if (!machine.empty()) {
            throw VoyemuError("MACHINE_PATH", "positional machine excludes --machine");
        }

        const auto selected = voyemu::inspect_machine_path(
                result.machine_path, !internal && launch ? &result.launch_pin.emplace() : nullptr);

        if (result.profile_explicit && result.profile != selected.profile) {
            throw VoyemuError("MACHINE_PATH", "explicit profile differs from machine manifest");
        }

        result.machine_path = selected.seed;
        result.profile = selected.profile;
    }

    if (internal && result.profile.empty()) {
        throw LocalizedError("PROFILE_NAME", "error.profile_required",
                             {{"command", result.command}});
    }

    if (!result.providers.empty() && result.command != "start") {
        throw LocalizedError("PROVIDER_ARGUMENT", "error.provider_scope");
    }

    if (!result.reuse_qnx.empty() || !result.reuse_qnx_sha256.empty() ||
        !result.reuse_qnx_source.empty()) {
        if (result.command != "build" || !result.cluster || !result.multimedia ||
            result.reuse_qnx.empty() || !sha256_text(result.reuse_qnx_sha256)) {
            throw LocalizedError("CLI_ARGUMENT", "error.reuse_qnx");
        }
    }

    if (result.offline && result.command != "deps" && result.command != "build" &&
        result.command != "export") {
        throw LocalizedError("CLI_ARGUMENT", "error.offline_scope");
    }

    // build and export read their OEM inputs only from the explicit --source: no environment,
    // cache or retained originals replace the missing option.
    if (result.source.empty() && (result.command == "build" || result.command == "export")) {
        throw LocalizedError("CLI_ARGUMENT", "error.source_required",
                             {{"command", result.command}});
    }

    if (result.command == "export" && result.export_output.empty()) {
        throw LocalizedError("CLI_ARGUMENT", "error.export_output_required");
    }

    if ((result.exclusive || !result.ownership_id.empty()) && result.command != "start") {
        throw VoyemuError("CLI_ARGUMENT", "exclusive ownership is only valid for start");
    }

    if (!result.ownership_id.empty() && (!result.exclusive || !hex_text(result.ownership_id, 32))) {
        throw VoyemuError("CLI_ARGUMENT", "valid exclusive ownership ID required");
    }

    if (!result.request_file.empty() && result.command != "test") {
        throw LocalizedError("CLI_ARGUMENT", "error.request_scope");
    }

    if (result.resume && result.command != "start" && result.command != "restart" &&
        result.command != "_supervise") {
        throw LocalizedError("CLI_ARGUMENT", "error.resume_scope");
    }

    if (!machine.empty() && (!voyemu::valid_profile_name(machine) ||
                             (result.command != "start" && result.command != "restart" &&
                              result.command != "_supervise" && result.command != "check" &&
                              result.command != "build"))) {
        throw VoyemuError("MACHINE_ARGUMENT",
                          "valid machine child name requires start/restart/check/build");
    }

    if ((result.profile_explicit || !result.profile.empty()) &&
        !voyemu::valid_profile_name(result.profile)) {
        throw LocalizedError("PROFILE_NAME", "error.unsafe_profile");
    }

    if (result.command == "help" || result.command == "--help" || result.command == "--version") {
        return result;
    }

    if (result.root.empty()) {
        const auto executable_root = executable.parent_path();
        const auto profiles = std::filesystem::symlink_status(executable_root / "profiles");

        // Reject a linked profiles directory below rather than silently switching installations.
        if (std::filesystem::is_directory(profiles) || std::filesystem::is_symlink(profiles) ||
            local_state(executable_root)) {
            result.root = executable_root;
        } else {
            for (const auto &directory : os::ancestors(executable_root)) {
                if (project_source_checkout(directory)) {
                    result.root = directory;
                    break;
                }
            }
        }

        if (result.root.empty()) {
            const auto current = std::filesystem::current_path();

            if (local_state(current)) {
                result.root = current;
            }
        }
    }

    if (!result.root.empty()) {
        result.root = std::filesystem::canonical(result.root);

        if (std::filesystem::is_symlink(result.root / "profiles")) {
            throw VoyemuError("STATE_PATH", "profiles directory must not be a symlink");
        }
    } else if (os::platform_name == "macOS") {
        result.root = macos_installation_root();
    }

    if (!result.build_destination.empty()) {
        const auto supplied = result.build_destination;

        if (result.root.empty() || supplied != supplied.lexically_normal() ||
            !voyemu::valid_profile_name(path_utf8(supplied.filename()))) {
            throw LocalizedError("CLI_ARGUMENT", "error.destination_name");
        }

        const auto target = supplied.is_absolute() ? supplied : result.root / supplied;
        const auto parent = result.root / "machines";

        if (target.parent_path() != parent ||
            std::filesystem::is_symlink(std::filesystem::symlink_status(parent)) ||
            (std::filesystem::exists(parent) && (!std::filesystem::is_directory(parent) ||
                                                 std::filesystem::canonical(parent) != parent)) ||
            std::filesystem::is_symlink(std::filesystem::symlink_status(target))) {
            throw LocalizedError("CLI_ARGUMENT", "error.destination_parent",
                                 {{"path", path_utf8(parent)}});
        }

        // Only --force changes an existing machine.
        if (std::filesystem::exists(target) && !result.force_existing) {
            throw LocalizedError("CLI_ARGUMENT", "error.machine_exists",
                                 {{"machine", voyemu::progress::path_text(target)}});
        }

        result.build_destination = target;
        machine = path_utf8(target.filename());
    }

    if (!result.machine_path.empty()) {
        if (result.root.empty()) {
            throw LocalizedError("MACHINE_PATH", "error.installation_missing");
        }

        machine = voyemu::machine_path_name(result.root, {result.machine_path, result.profile});
    }

    result.machine = voyemu::machine_identity(result.profile, machine);

    if (!result.cluster_explicit && !result.root.empty() &&
        (result.command == "start" || result.command == "restart")) {
        result.cluster = result.machine_path.empty()
                                 ? voyemu::ordinary_native_launch_file(
                                           voyemu::profile_launch_directory(
                                                   result.root, result.profile, result.machine) /
                                           "cluster-launch.json")
                                 : voyemu::read_private_json(result.machine_path / "runtime.json",
                                                             128 * 1024)
                                           .contains("qnx");
    }

    if (result.seconds && !result.cluster) {
        throw LocalizedError("CLI_ARGUMENT", "error.seconds_cluster");
    }

    return result;
}
} // namespace voyemu::cli

#include "cli_commands.hpp"
#include "cli_session_host.hpp"
#include "cluster_window.hpp"
#include "os/android_offscreen.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "session_reply.hpp"

namespace voyemu::cli {
namespace {
// The runtime configuration of the machine scope selects the machine directory of the command:
// the same seed, or the same canonical machine prepared on another host of this installation.
void require_selected_activation(const Arguments &args, const voyemu::Json &activation) {
    const bool same_seed = activation.value("seed", std::string{}) == path_utf8(args.machine_path);

    if (activation.value("profile", std::string{}) != args.profile ||
        voyemu::canonical_machine_name(args.profile, activation.value("machine", std::string{})) !=
                args.machine.name ||
        (!same_seed && !voyemu::portable_configuration_from_other_host(
                               activation, args.root, args.profile, args.machine, args.machine_path,
                               voyemu::sha256_file(args.machine_path / "runtime.json")))) {
        throw voyemu::cli::LocalizedError("MACHINE_SOURCE", "error.other_machine_stopped");
    }
}
} // namespace

voyemu::Json active_record(const Arguments &args) {
    return voyemu::read_private_json(
            voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                    (args.profile + ".json"),
            4096);
}

namespace {
std::optional<Json> pristine_status(const Arguments &args) {
    if (!args.machine_path.empty()) {
        const auto active = voyemu::native_current_active_directory(args.root, args.profile,
                                                                    args.machine);
        bool ordinary = true;

        for (const auto &path : voyemu::os::ancestors(active)) {
            if (std::filesystem::is_symlink(std::filesystem::symlink_status(path))) {
                ordinary = false;
                break;
            }
        }

        const auto sessions = voyemu::native_machine_directory(args.root, args.profile,
                                                               args.machine) /
                              "sessions";
        const auto history = std::filesystem::symlink_status(sessions);

        if (ordinary && voyemu::ordinary_native_launch_file(args.machine_path / "profile.json") &&
            std::filesystem::symlink_status(active / (args.profile + ".json")).type() ==
                    std::filesystem::file_type::not_found &&
            (history.type() == std::filesystem::file_type::not_found ||
             (std::filesystem::is_directory(history) && std::filesystem::is_empty(sessions)))) {
            (void)voyemu::portable_profile_definition(args.root, args.profile, args.machine,
                                                      args.machine_path);

            return Json{{"ok", true},
                        {"profile", args.profile},
                        {"machine", args.machine.selector()},
                        {"machine_seed", path_utf8(args.machine_path)},
                        {"stopped", true},
                        {"deliveries",
                         {{"android", {{"status", "not_started"}}},
                          {"qnx", {{"status", "not_started"}}}}}};
        }
    }

    return std::nullopt;
}

voyemu::Json active_request(const Arguments &args, const voyemu::Json &op) {
    if (op.at("op") == "status") {
        if (const auto pristine = pristine_status(args)) {
            return *pristine;
        }
    }

    const auto record = active_record(args);
    const auto id = record.at("session_id");

    if (op.at("op") == "status") {
        const auto session_id = id.get<std::string>();

        if (hex_text(session_id, 32)) {
            const auto directory = voyemu::native_session_directory(args.root, args.profile,
                                                                    args.machine, session_id);
            const auto recorded_directory = record.value("directory", std::string{});

            if ((recorded_directory == path_utf8(directory) ||
                 voyemu::same_wine_host_path(recorded_directory, directory)) &&
                std::filesystem::exists(directory / "runtime.json")) {
                auto terminal = voyemu::read_private_json(directory / "runtime.json");

                if (terminal.value("stopped", false) &&
                    terminal.value("session_id", std::string{}) == session_id &&
                    terminal.value("endpoint", std::string{}) ==
                            record.at("endpoint").get<std::string>() &&
                    active_record(args) == record) {
                    if (!args.machine_path.empty()) {
                        require_selected_activation(
                                args, voyemu::read_private_json(
                                              voyemu::native_machine_directory(
                                                      args.root, args.profile, args.machine) /
                                              "activation.json"));

                        terminal["machine_seed"] = path_utf8(args.machine_path);
                    }

                    terminal["ok"] = true;

                    return terminal;
                }
            }
        }
    }

    auto invoke = [&](voyemu::Json operation) {
        operation["schema"] = 1;
        operation["session_id"] = id;
        auto response = voyemu::request(record.at("endpoint").get<std::string>(), operation,
                                        operation.value("op", std::string{}) == "stop"
                                                ? voyemu::request_timeout_limit_ms("stop")
                                                : 10000);

        if (response.value("session_id", std::string{}) != id.get<std::string>()) {
            throw VoyemuError("SESSION_IDENTITY", "stale supervisor");
        }

        return response;
    };

    if (!args.machine_path.empty()) {
        const auto current = invoke({{"op", "status"}});

        if (!voyemu::machine_session_matches(args.root, {args.machine_path, args.profile},
                                             current)) {
            throw voyemu::cli::LocalizedError("MACHINE_SOURCE", "error.other_machine_active");
        }

        if (op.at("op") == "status") {
            return current;
        }
    }

    return invoke(op);
}

void wait_stopped_epoch(const Arguments &args, const voyemu::Json &reply, bool foreign_host = false,
                        bool launch_held = false) {
    auto id = reply.at("session_id").get<std::string>();

    if (!hex_text(id, 32)) {
        throw VoyemuError("SESSION_IDENTITY", "invalid stopped epoch");
    }

    auto directory = voyemu::native_session_directory(args.root, args.profile, args.machine, id);
    auto endpoint = path_from_utf8(reply.at("endpoint").get<std::string>());
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);

    while (std::chrono::steady_clock::now() < deadline) {
        auto terminal = voyemu::read_private_json(directory / "runtime.json");

        if (terminal.value("session_id", std::string{}) != id ||
            terminal.value("endpoint", std::string{}) != path_utf8(endpoint)) {
            throw VoyemuError("SESSION_IDENTITY", "stopped epoch record changed");
        }

        // The two hosts use different IPC mechanisms. A verified terminal epoch
        // from the other host is fenced by the shared supervisor byte-range lock.
        bool gone = foreign_host;

        if (!foreign_host) {
            gone = session_endpoint_gone(endpoint, id);
        }

        if (terminal.value("stopped", false)) {
            auto active = active_record(args);

            if (active.value("session_id", std::string{}) != id) {
                return;
            }

            std::optional<OperationLock> launch, supervisor;
            bool exclusive = false;

            try {
                const auto active_directory = voyemu::native_current_active_directory(
                        args.root, args.profile, args.machine);

                if (!launch_held) {
                    launch.emplace(active_directory / (args.profile + ".launch.lock"));
                }

                supervisor.emplace(active_directory / (args.profile + ".supervisor.lock"));
                exclusive = true;
            } catch (const std::exception &) {
                // A contended lease is retried until the deadline.
                exclusive = false;
            }

            if (exclusive) {
                if (active_record(args).value("session_id", std::string{}) != id) {
                    return;
                }

                if (foreign_host ? gone
                                 : finish_stopped_epoch(directory, id, endpoint, gone, deadline)) {
                    return;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    throw VoyemuError("SESSION_STOP_TIMEOUT_UNKNOWN",
                      "own stopped epoch still holds supervisor lock");
}

bool passion_profile(const Arguments &args) {
    return voyemu::embedded_profile_declares(args.profile, voyemu::ProfilePlatform::passion,
                                             voyemu::ProfileBoard::sa8155);
}

voyemu::Json profile_startup_definition(const Arguments &args) {
    if (voyemu::qinggan11_wheel_provider_profile(args.profile) || passion_profile(args) ||
        voyemu::portable_runtime_available(args.root, args.profile, args.machine,
                                           args.machine_path)) {
        return voyemu::portable_profile_definition(args.root, args.profile, args.machine,
                                                   args.machine_path);
    }

    return voyemu::embedded_profile(args.profile).at("definition");
}

voyemu::Json profile_startup_values(const Arguments &args, const voyemu::Json &definition) {
    if (voyemu::qinggan11_wheel_provider_profile(args.profile)) {
        return voyemu::qinggan11_startup_values(definition);
    }

    if (passion_profile(args)) {
        return voyemu::passion_startup_values(definition);
    }

    return definition.value("initial_state", voyemu::Json::object());
}

voyemu::Json startup_vehicle_state(const Arguments &args) {
    const auto definition = profile_startup_definition(args);
    auto profile_values = profile_startup_values(args, definition);
    voyemu::Json saved;

    if (args.resume) {
        const auto path = voyemu::native_current_active_directory(args.root, args.profile,
                                                                  args.machine)
                                  .parent_path() /
                          "state/vehicle-state.json";

        if (std::filesystem::symlink_status(path).type() == std::filesystem::file_type::not_found) {
            throw VoyemuError("VEHICLE_STARTUP",
                              "saved scenario missing: " + path_utf8(path) +
                                      "; use fresh scenario or provide a saved vehicle "
                                      "scenario before explicit resume");
        }

        saved = voyemu::read_private_json(path, voyemu::vehicle_state_bytes);
    }

    return voyemu::select_vehicle_startup(args.resume ? voyemu::VehicleStartup::resume
                                                      : voyemu::VehicleStartup::fresh,
                                          voyemu::profile_vehicle_catalog(definition),
                                          profile_values, args.resume ? &saved : nullptr);
}
} // namespace

int supervise(Arguments args, const std::filesystem::path &current_program) {
    if (args.root.empty() || args.session.empty() || args.token.size() != 32) {
        throw VoyemuError("SUPERVISOR_ARGUMENT", "private invocation incomplete");
    }

    const auto active_directory = voyemu::native_current_active_directory(args.root, args.profile,
                                                                          args.machine);
    voyemu::ensure_private_directory(active_directory);
    OperationLock ownership(active_directory / (args.profile + ".supervisor.lock"));

    if (args.machine.selected) {
        args.machine_path =
                path_from_utf8(voyemu::read_private_json(args.session / "machine-selection.json")
                                       .at("seed")
                                       .get<std::string>());
    }

    if (!args.machine_path.empty()) {
        require_machine_restore_complete(args.machine_path);
    }

    // Guest snapshots never choose the host scenario. Fresh launches use a session-owned
    // working file; an explicit resume copies the legacy scenario without modifying it.
    auto selected = startup_vehicle_state(args);
    const auto working = args.session / "vehicle-state.json";

    if (std::filesystem::exists(working) || std::filesystem::is_symlink(working)) {
        throw VoyemuError("VEHICLE_STARTUP", "fresh session working path required");
    }

    voyemu::write_private_json(working, selected, voyemu::vehicle_state_bytes);
    auto owned_session = voyemu::Session::for_machine_start(args.session, args.token,
                                                            current_program);
    auto &session = *owned_session;

    if (std::filesystem::exists(args.session / "providers.json")) {
        session.set_test_providers(
                voyemu::read_private_json(args.session / "providers.json", 65536), args.profile);
    }

    session.set_media_input(voyemu::api::media_input(args.session, args.token));

    const auto selection = args.machine.selected ? args.session / "machine-selection.json"
                                                 : std::filesystem::path{};
    voyemu::ControlServer server(
            session.endpoint(),
            [&](const auto &op) {
                return session_reply(session, op, selection);
            },
            [&] {
                session.tick_inputs();
            });
    voyemu::record_session_endpoint(args.session, args.token, session.endpoint());
    auto prepared = voyemu::profile_launch_directory(args.root, args.profile, args.machine);
    const auto activation_file = prepared / "activation.json";
    const auto activation = args.machine.selected ||
                                            voyemu::ordinary_native_launch_file(activation_file)
                                    ? voyemu::read_private_json(activation_file)
                                    : voyemu::Json::object();
    bool cluster_available = true;

    if (args.machine.selected) {
        const auto pin = voyemu::read_private_json(args.session / "machine-selection.json");
        const auto selected =
                voyemu::inspect_machine_path(path_from_utf8(pin.at("seed").get<std::string>()));

        if (selected.profile != args.profile ||
            !voyemu::machine_selector_matches(args.root, selected, args.machine.selector())) {
            throw VoyemuError("MACHINE_SOURCE", "selected seed identity differs");
        }

        if (voyemu::canonical_machine_name(args.profile,
                                           activation.at("machine").get<std::string>()) !=
                    args.machine.name ||
            activation.at("manifest_sha256") != pin.at("manifest_sha256")) {
            throw VoyemuError("MACHINE_SOURCE", "selected seed changed before supervisor launch");
        }

        cluster_available = voyemu::read_private_json(selected.seed / "runtime.json", 128 * 1024)
                                    .contains("qnx");
    }

    const auto cluster_launch = prepared / "cluster-launch.json";
    const bool cluster_prepared = cluster_available &&
                                  !activation.value("cluster_rebind_pending", false) &&
                                  voyemu::ordinary_native_launch_file(cluster_launch);

    if (args.cluster && !cluster_prepared) {
        throw voyemu::cli::LocalizedError("MACHINE_NOT_PREPARED", "error.qnx_not_prepared");
    }

    voyemu::Json android_spec = voyemu::Json::object();

    if (args.multimedia) {
        android_spec = voyemu::read_private_json(prepared / "android-launch.json");

        // Diagnostic WAV follows the same trust boundary as -allow-host-audio: the canonical
        // machine/profile launch specification decides. No ambient environment opt-in exists.
        // The macOS Emulator draws into the host window of the supervisor.
        if (voyemu::os::platform_name == "macOS") {
            android_spec["env"]["VOYEMU_HOST_WINDOW_RECORD"] =
                    path_utf8(args.session / "media-window.json");
            android_spec["env"]["VOYEMU_HOST_PIXEL_SIZE"] = "3840x720";
            android_spec["env"]["VOYEMU_HOST_LAYOUT_ROLE"] = "multimedia";
        }

        if (args.background) {
            android_spec["headless"] = true;

            for (const auto &[key, value] :
                 os::android_offscreen_environment(android_spec.value("gpuMode", std::string{}))) {
                if (!android_spec["env"].contains(key)) {
                    android_spec["env"][key] = value;
                }
            }

            auto &launch_args = android_spec["args"];

            if (std::find(launch_args.begin(), launch_args.end(), voyemu::Json("-no-window")) ==
                launch_args.end()) {
                launch_args.push_back("-no-window");
            }
        }

        voyemu::apply_android_network(android_spec, args.network);

        // --microphone=yes opens the default host input for this session only; the canonical
        // launch specification never records it.
        if (args.microphone) {
            android_spec["microphone"] = true;
        }

        const bool cold = machine_restore_cold(args.machine_path, MachineGuest::android);
        session.attach_android(android_spec, cold);

        if (cold) {
            consume_machine_restore_cold(args.machine_path, MachineGuest::android);
        }
    }

    const bool unified = args.multimedia && android_spec.contains("frontend");

    if (cluster_prepared) {
        session.configure_cluster(voyemu::read_private_json(cluster_launch), args.seconds);
    }

    if (unified) {
        // The Windows frontend always runs as its own background window.
        session.attach_frontend(android_spec.at("frontend"), args.cluster || cluster_prepared,
                                voyemu::os::host_windows || args.background);
    }

    voyemu::logging::write(voyemu::logging::Level::info, "supervisor", "android.started",
                           {{"session_id", args.token}, {"with_cluster", args.cluster}});

    if (args.cluster) {
        if (!unified && !args.background) {
            const auto seed = args.machine_path.empty() ? args.root / "machines" / args.machine.name
                                                        : args.machine_path;
            session.set_ui(cluster_window_process(current_program, args.session, session.endpoint(),
                                                  seed,
                                                  profile_title(profile_startup_definition(args))));
        }

        const bool cold = machine_restore_cold(args.machine_path, MachineGuest::qnx);
        session.attach_cluster(voyemu::read_private_json(cluster_launch), args.seconds, cold);

        if (cold) {
            consume_machine_restore_cold(args.machine_path, MachineGuest::qnx);
        }
    }

    voyemu::write_private_json(
            voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                    (args.profile + ".json"),
            {{"schema", 1},
             {"session_id", args.token},
             {"profile", args.profile},
             {"endpoint", path_utf8(session.endpoint())},
             {"directory", path_utf8(args.session)}});
    std::atomic<bool> server_stop = false;
    std::exception_ptr error;
    std::thread thread([&] {
        try {
            server.serve(server_stop);
        } catch (...) {
            error = std::current_exception();
            server_stop = true;
        }
    });
    try {
        while (!interrupted && !server_stop && !session.stopped() &&
               !voyemu::supervisor_stop_requested(args.session)) {
            session.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    } catch (...) {
        server_stop = true;
        thread.join();
        session.stop();
        throw;
    }

    server_stop = true;
    thread.join();
    session.stop();
    voyemu::logging::write(voyemu::logging::Level::info, "supervisor", "session.stopped",
                           {{"session_id", args.token}});

    if (error) {
        std::rethrow_exception(error);
    }

    return 0;
}

std::optional<int> restart_command(Arguments &args, const Emit &emit) {
    {
        OperationLock preflight(
                voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                (args.profile + ".launch.lock"));

        if (!args.machine_path.empty()) {
            voyemu::bind_machine_configuration(args.root, args.profile, args.machine,
                                               args.machine_path, voyemu::os::executable_path(),
                                               args.multimedia, args.cluster);
        }
    }
    const auto prepared = voyemu::profile_launch_directory(args.root, args.profile, args.machine);

    if ((args.multimedia &&
         !voyemu::ordinary_native_launch_file(prepared / "android-launch.json")) ||
        (args.cluster && !voyemu::ordinary_native_launch_file(prepared / "cluster-launch.json")) ||
        (!args.multimedia && !args.cluster)) {
        throw voyemu::cli::LocalizedError("MACHINE_NOT_PREPARED", "error.restart_not_prepared");
    }

    auto response = active_request(args, {{"op", "stop"}});

    if (!response.value("ok", false)) {
        emit(response);

        return 4;
    }

    wait_stopped_epoch(args, response);
    args.command = "start";

    return std::nullopt;
}

int session_command(const Arguments &args, const Emit &emit) {
    if (args.command == "stop") {
        if (const auto terminal = stop_without_supervisor(args)) {
            emit(*terminal);

            return 0;
        }

        if (const auto pristine = pristine_status(args)) {
            const auto activation = native_machine_directory(args.root, args.profile,
                                                             args.machine) /
                                    "activation.json";

            if (std::filesystem::exists(std::filesystem::symlink_status(activation))) {
                require_selected_activation(args, read_private_json(activation, 128 * 1024));
            }

            emit(*pristine);

            return 0;
        }
    }

    Json operation{{"op", args.command}};

    if (args.command == "patch") {
        operation["values"] = args.values;
    }

    auto response = active_request(args, operation);

    if (args.command == "stop" && response.value("ok", false)) {
        wait_stopped_epoch(args, response);
    }

    emit(response);

    return response.value("ok", false) ? 0 : 4;
}

int machine_snapshot_command(const Arguments &args, const Emit &emit) {
    namespace fs = std::filesystem;
    const auto scoped = native_machine_directory(args.root, args.profile, args.machine);
    const auto active = scoped / "active";
    const auto busy = [] {
        throw LocalizedError("SESSION_LOCK", "error.profile_busy");
    };

    for (const auto &directory : os::ancestors(active)) {
        if (fs::is_symlink(directory) || (fs::exists(directory) && os::reparse_point(directory))) {
            busy();
        }
    }

    const OperationLock launch(active / (args.profile + ".launch.lock"));
    const OperationLock supervisor(active / (args.profile + ".supervisor.lock"));
    const auto verify_stopped = [&] {
        const auto activation_file = scoped / "activation.json";

        if (fs::exists(fs::symlink_status(activation_file))) {
            require_selected_activation(args, read_private_json(activation_file, 128 * 1024));
        } else if (fs::exists(fs::symlink_status(scoped / "android"))) {
            throw VoyemuError("MACHINE_SOURCE", "runtime disk ownership is not established");
        }

        const auto record_file = active / (args.profile + ".json");

        if (!fs::exists(fs::symlink_status(record_file))) {
            const auto sessions = scoped / "sessions";

            if (fs::exists(fs::symlink_status(sessions)) &&
                (!os::owned_file_object(sessions, true).object || !fs::is_empty(sessions))) {
                busy();
            }

            return;
        }

        const auto owner = active_record(args);
        const auto id = owner.at("session_id").get<std::string>();

        if (!hex_text(id, 32)) {
            busy();
        }

        const auto directory = native_session_directory(args.root, args.profile, args.machine, id);
        const auto recorded = owner.at("directory").get<std::string>();
        const bool foreign = same_wine_host_path(recorded, directory);
        const auto endpoint = owner.at("endpoint").get<std::string>();

        if ((!foreign && path_from_utf8(recorded) != directory) ||
            !os::owned_file_object(directory.parent_path(), true).object ||
            !os::owned_file_object(directory, true).object) {
            busy();
        }

        const auto terminal = read_private_json(directory / "runtime.json");

        if (terminal.at("session_id") != id || terminal.at("endpoint") != endpoint ||
            !terminal.value("stopped", false) ||
            (!foreign && !session_endpoint_gone(endpoint, id))) {
            busy();
        }

        if constexpr (!os::host_windows) {
            if (!foreign) {
                await_session_resources(directory, std::chrono::steady_clock::now());
            }
        }
    };
    const auto result = machine_snapshot(args.root, args.machine, args.machine_path,
                                         args.snapshot_name, args.command == "restore",
                                         verify_stopped);
    emit(result);

    return result.at("status") == "rolled_back" ? 4 : 0;
}

int start_command(Arguments &args, const Emit &emit) {
    OperationLock lock(
            voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
            (args.profile + ".launch.lock"));

    // Resolve implicit installed machines before checking the previous epoch. Sources
    // have no portable manifest and keep the authoring selector.
    if (args.private_start && args.machine_path.empty()) {
        const auto seed = args.root / "machines" / args.machine.name;

        if (std::filesystem::exists(std::filesystem::symlink_status(seed / "runtime.json"))) {
            const auto selected = voyemu::inspect_machine_path(seed);

            if (selected.profile != args.profile ||
                !voyemu::machine_selector_matches(args.root, selected, args.machine.selector())) {
                throw VoyemuError("MACHINE_SOURCE", "selected machine differs from API identity");
            }

            args.machine_path = selected.seed;
            args.machine = voyemu::machine_identity(args.profile, args.machine.name);
        }
    }

    auto record = voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                  (args.profile + ".json");
    Json existing = Json::object();

    if (std::filesystem::exists(record)) {
        try {
            existing = active_request(args, {{"op", "status"}});
        } catch (const std::exception
                         &) { /* Ignored: an unreachable session has no status to report. */
        }
    }

    if (existing.value("ok", false) && !existing.value("stopped", true)) {
        if ((args.cluster_explicit && (existing.value("qnx_pid", 0) > 0) != args.cluster) ||
            (args.multimedia_explicit &&
             (existing.value("android_pid", 0) > 0) != args.multimedia)) {
            throw voyemu::cli::LocalizedError("MACHINE_SCOPE", "error.scope_differs");
        }

        if (args.exclusive) {
            throw VoyemuError("TEST_SESSION_ACTIVE",
                              "selected profile already has a live session; create never attaches");
        }

        if (!args.machine_path.empty() &&
            !voyemu::machine_session_matches(args.root, {args.machine_path, args.profile},
                                             existing)) {
            throw VoyemuError("MACHINE_SOURCE", "live session uses another machine");
        }

        check_live_network(args, existing);
        emit(existing);

        return 0;
    }

    // Spontaneous guest/window exit can publish terminal state before the supervisor
    // releases its lock. Fence that exact owned epoch just as stop/restart do before
    // starting the next one.
    if (std::filesystem::exists(record)) {
        const auto prior = active_record(args);
        const auto id = prior.at("session_id").get<std::string>();

        if (!hex_text(id, 32)) {
            throw VoyemuError("SESSION_IDENTITY", "invalid previous epoch");
        }

        const auto previous_directory = voyemu::native_session_directory(args.root, args.profile,
                                                                         args.machine, id);
        const auto terminal_file = previous_directory / "runtime.json";
        const auto recorded_directory = prior.at("directory").get<std::string>();
        const bool foreign_host = voyemu::same_wine_host_path(recorded_directory,
                                                              previous_directory);
        const std::filesystem::path prior_directory = path_from_utf8(recorded_directory);

        if (!foreign_host &&
            (!prior_directory.is_absolute() ||
             !voyemu::same_directory_tail(prior_directory, previous_directory, 3))) {
            throw VoyemuError("SESSION_IDENTITY", "previous session directory differs");
        }

        if (foreign_host && !voyemu::ordinary_native_launch_file(terminal_file)) {
            throw VoyemuError("SESSION_IDENTITY", "other host has no terminal session record");
        }

        if (voyemu::ordinary_native_launch_file(terminal_file)) {
            const auto terminal = voyemu::read_private_json(terminal_file);

            if (foreign_host && !terminal.value("stopped", false)) {
                throw voyemu::cli::LocalizedError("SESSION_LOCK", "error.other_host_session");
            }

            if (terminal.value("stopped", false)) {
                const auto owner =
                        voyemu::read_private_json(previous_directory / "session-owner.json", 4096);
                // The supervisor and the CLI can spell the same session directory with
                // either separator, so the terminal epoch is fenced on path identity rather
                // than on the text of one spelling. A record prepared on another host can
                // also carry its own root, so compare the trailing components.
                const auto owner_path = owner.at("directory").get<std::string>();
                const std::filesystem::path owner_directory = path_from_utf8(owner_path);
                const bool same_directory =
                        foreign_host ? voyemu::same_wine_host_path(owner_path, previous_directory)
                                     : owner_directory.is_absolute() &&
                                               voyemu::same_directory_tail(owner_directory,
                                                                           previous_directory, 3);

                if (terminal.at("session_id") != id ||
                    terminal.at("endpoint") != prior.at("endpoint") ||
                    owner.at("session_id") != id || !same_directory ||
                    owner.value("origin", std::string{}) != "voyemu-native-supervisor" ||
                    owner.value("creator_pid", 0) <= 0) {
                    throw VoyemuError("SESSION_IDENTITY",
                                      "previous terminal epoch ownership differs");
                }

                wait_stopped_epoch(args, terminal, foreign_host, true);
            }
        }
    }

    // Reject an invalid explicit scenario before binding can rewrite host configuration.
    if (args.resume && (args.multimedia || args.cluster)) {
        (void)startup_vehicle_state(args);
    }

    if (!args.machine_path.empty()) {
        voyemu::bind_machine_configuration(args.root, args.profile, args.machine, args.machine_path,
                                           voyemu::os::executable_path(), args.multimedia,
                                           args.cluster);
    }

    const auto scoped = voyemu::profile_launch_directory(args.root, args.profile, args.machine);
    const bool require_cluster = !(args.cluster_explicit && !args.cluster);

    if (args.multimedia && !voyemu::ordinary_native_launch_file(scoped / "android-launch.json")) {
        throw voyemu::cli::LocalizedError("MACHINE_NOT_PREPARED", "error.not_built");
    }

    if (!args.cluster && !args.multimedia) {
        throw voyemu::cli::LocalizedError("CLI_ARGUMENT", "error.no_subsystem");
    }

    auto prepared = voyemu::profile_launch_directory(args.root, args.profile, args.machine);

    if (args.multimedia && !voyemu::ordinary_native_launch_file(prepared / "android-launch.json")) {
        throw voyemu::cli::LocalizedError("PROFILE_NOT_PREPARED", "error.unprepared_native");
    }

    if (args.cluster && !voyemu::ordinary_native_launch_file(prepared / "cluster-launch.json")) {
        throw voyemu::cli::LocalizedError("PROFILE_NOT_PREPARED", "error.unprepared_qnx");
    }

    if (args.refresh_host) {
        RefreshFence fence(args);

        if (!voyemu::portable_runtime_available(args.root, args.profile, args.machine,
                                                args.machine_path)) {
            throw VoyemuError("HOST_REFRESH_SOURCE", "portable factory required");
        }

        fence.before_activation();
        voyemu::activate_built_profile(args.root, args.profile, args.machine, require_cluster, true,
                                       args.machine_path);
        fence.after_activation();
    }

    if (!args.resume) {
        (void)startup_vehicle_state(args);
    }

    record = voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
             (args.profile + ".json");

    // A concurrent start of another machine can lease the selected Android tuple first; its
    // supervisor then exits with ANDROID_PORT_BUSY and binding selects another tuple.
    for (unsigned attempt = 1;; ++attempt) {
        auto token = voyemu::random_token();
        auto session = voyemu::native_session_directory(args.root, args.profile, args.machine,
                                                        token);
        voyemu::ensure_private_directory(session);

        if (args.machine.selected) {
            const auto activation = voyemu::read_private_json(prepared / "activation.json");
            voyemu::write_private_json(
                    session / "machine-selection.json",
                    {{"machine", args.machine.selector()},
                     {"seed", path_utf8((args.machine_path.empty()
                                                 ? args.root / "machines" / args.machine.name
                                                 : args.machine_path))},
                     {"manifest_sha256", activation.at("manifest_sha256")}});
        }

        if (!args.providers.empty()) {
            Json manifests = Json::array();

            for (const auto &path : args.providers) {
                manifests.push_back(voyemu::read_private_json(path, 16384));
            }

            voyemu::write_private_json(session / "providers.json", manifests);
        }

        if (args.exclusive) {
            voyemu::write_private_json(
                    session / "automation-owner.json",
                    {{"schema", 1},
                     {"session_id", token},
                     {"profile", args.profile},
                     {"ownership_id",
                      args.ownership_id.empty() ? voyemu::random_token() : args.ownership_id}});
        }

        voyemu::ProcessSpec spec;
        spec.executable = voyemu::os::executable_path();
        spec.arguments = {"_supervise",       "--root",     path_utf8(args.root),
                          "--profile",        args.profile, "--session",
                          path_utf8(session), "--token",    token};

        if (args.machine.selected) {
            spec.arguments.push_back("--machine");
            spec.arguments.push_back(args.machine.selector());
        }

        if (args.background) {
            spec.arguments.push_back("--background");
        }

        if (args.resume) {
            spec.arguments.push_back("--resume");
        }

        spec.arguments.push_back(args.network ? "--network=yes" : "--network=no");

        if (args.microphone_explicit) {
            spec.arguments.push_back(args.microphone ? "--microphone=yes" : "--microphone=no");
        }

        if (args.seconds) {
            spec.arguments.push_back("--seconds");
            spec.arguments.push_back(std::to_string(*args.seconds));
        }

        spec.arguments.push_back(args.cluster ? "--cluster=on" : "--cluster=off");
        spec.arguments.push_back(args.multimedia ? "--multimedia=on" : "--multimedia=off");
        spec.directory = args.root;
        spec.output = session / "supervisor.log";
        spec.detached = true;
        auto child = voyemu::ChildProcess::launch(spec);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
        bool leased = false;

        while (std::chrono::steady_clock::now() < deadline && !interrupted) {
            if (!child.alive()) {
                const auto log = session / "supervisor.log";

                if (attempt < 8 && args.multimedia && !args.machine_path.empty() &&
                    voyemu::supervisor_log_code(log) == "ANDROID_PORT_BUSY") {
                    leased = true;
                    break;
                }

                throw voyemu::supervisor_exit_error(log, child.exit_code());
            }

            if (std::filesystem::exists(record)) {
                bool ready = false;
                try {
                    auto active = active_record(args);

                    if (active.at("session_id").get<std::string>() == token) {
                        auto response = voyemu::request(active.at("endpoint").get<std::string>(),
                                                        {{"op", "status"}, {"session_id", token}},
                                                        500);

                        if (response.value("ok", false)) {
                            ready = true;
                            Json output{{"ok", true},
                                        {"session_id", token},
                                        {"endpoint", active.at("endpoint")},
                                        {"with_cluster", args.cluster},
                                        {"with_multimedia", args.multimedia},
                                        {"runtime", "native C++"}};
                            const auto android = response.value("deliveries", Json::object())
                                                         .value("android", Json::object());

                            for (const char *key : {"audio", "microphone"}) {
                                if (android.contains(key)) {
                                    output[key] = android.at(key);
                                }
                            }

                            voyemu::append_start_machine_identity(
                                    output, response, args.machine,
                                    args.private_start && args.exclusive ? args.machine_path
                                                                         : std::filesystem::path{});
                            child.detach();
                            emit(output);

                            return 0;
                        }
                    }
                } catch (const std::exception &) {
                    // Only retry an unreachable session, never a failed ownership transfer.
                    if (ready) {
                        throw;
                    }
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        // Ctrl+C stops the starting supervisor, which stops its guests, instead of reporting a
        // timeout; a supervisor that does not exit in time is killed with its process.
        if (interrupted) {
            voyemu::stop_starting_supervisor(child, session, std::chrono::seconds(60));

            throw VoyemuError("INTERRUPTED", "start interrupted");
        }

        if (!leased) {
            throw LocalizedError(
                    "SUPERVISOR_TIMEOUT", "error.start_timeout",
                    {{"log", path_utf8(std::filesystem::absolute(session / "supervisor.log"))}});
        }

        voyemu::bind_machine_configuration(args.root, args.profile, args.machine, args.machine_path,
                                           voyemu::os::executable_path(), args.multimedia,
                                           args.cluster);
    }
}
} // namespace voyemu::cli

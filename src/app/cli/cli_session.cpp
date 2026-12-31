#include "cli_commands.hpp"
#include "cli_session_host.hpp"
#include "cluster_window.hpp"
#include "explicit_start.hpp"
#include "machine_lock.hpp"
#include "os/android_offscreen.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "session_reply.hpp"
#include "session_terminal.hpp"

namespace voyemu::cli {
namespace {
// The runtime configuration of the machine scope selects the machine directory of the command:
// the same seed, or the same canonical machine prepared on another host of this installation.
void require_activation_identity(const Arguments &args, const Json &activation) {
    if (activation.at("schema") != 1 || activation.at("kind") != "runtime-configuration" ||
        activation.value("profile", std::string{}) != args.profile ||
        canonical_machine_name(args.profile, activation.value("machine", std::string{})) !=
                args.machine.name) {
        throw LocalizedError("MACHINE_SOURCE", "error.other_machine_stopped");
    }
}

void require_selected_activation(const Arguments &args, const Json &activation) {
    require_activation_identity(args, activation);

    if (path_from_utf8(activation.at("seed").get<std::string>()) != args.machine_path) {
        const auto sha = sha256_file(args.machine_path / "runtime.json");

        if (activation.at("manifest_sha256") != sha ||
            (!portable_configuration_from_other_host(activation, args.root, args.profile,
                                                     args.machine, args.machine_path, sha) &&
             portable_configuration_relocated_from(activation, args.profile, args.machine,
                                                   args.machine_path)
                     .empty())) {
            throw LocalizedError("MACHINE_SOURCE", "error.other_machine_stopped");
        }
    }
}
} // namespace

// False means only the local hint is malformed. An unresolved lease always throws.
static bool try_resolve_execution(Arguments &args) {
    args.machine.execution.clear();

    if (machine_epoch_pending(args.machine_path)) {
        // Never fall through to a different scope on a partial reservation. Reconstruct the
        // expected directory locally before checking the lease and both filesystem objects.
        try {
            const auto file = os::read_owned_file(args.machine_path / ".voyemu-epoch.json", 16384);

            if (file.status != os::OwnedFile::Status::read) {
                explicit_start::busy(args);
            }

            const auto marker = Json::parse(file.bytes);
            const auto id = marker.at("session_id").get<std::string>();
            const auto directory = path_from_utf8(marker.at("directory").get<std::string>());
            const auto scope = path_utf8(directory.parent_path().parent_path().filename());

            if (scope.starts_with(".run-")) {
                args.machine.execution = scope.substr(5);
            }

            if (hex_text(id, 32) && args.machine.valid_for(args.profile) &&
                same_wine_host_path(
                        marker.at("directory").get<std::string>(),
                        native_session_directory(args.root, args.profile, args.machine, id))) {
                throw LocalizedError("SESSION_LOCK", "error.other_host_session");
            }

            if (!hex_text(id, 32) || !args.machine.valid_for(args.profile) ||
                directory != native_session_directory(args.root, args.profile, args.machine, id)) {
                explicit_start::busy(args);
            }

            require_machine_epoch(args.machine_path, directory);

            if (active_record(args).at("session_id") != id) {
                explicit_start::busy(args);
            }
        } catch (const LocalizedError &) {
            throw;
        } catch (const Json::exception &) {
            explicit_start::busy(args);
        } catch (const VoyemuError &) {
            explicit_start::busy(args);
        }

        return true;
    }

    const auto route = explicit_start::route(args);

    if (explicit_start::present(route)) {
        try {
            const auto record = read_private_json(route, 4096);
            const auto nonce = record.value("nonce", std::string{});

            if (record.value("schema", 0) != 1 || !hex_text(nonce, 32)) {
                return false;
            }

            args.machine.execution = explicit_start::execution_key(args, nonce);
        } catch (const Json::exception &) {
            return false;
        } catch (const VoyemuError &failure) {
            // Only a hint unreadable by format or size is stale data, never a verdict. The
            // read limit stays unchanged and path or ownership failures still reject.
            if (failure.code() != "STATE_EXTENT") {
                throw;
            }

            return false;
        }
    }

    return true;
}

void resolve_execution(Arguments &args) {
    if (!try_resolve_execution(args)) {
        explicit_start::busy(args);
    }
}

voyemu::Json active_record(const Arguments &args) {
    return voyemu::read_private_json(
            voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                    (args.profile + ".json"),
            4096);
}

namespace {
// A terminal record is not a lease. Check the local and physical leases without creating even
// the first lock file in a copied, never-started machine. A live reply cannot prove shutdown.
Json stopped_status(const Arguments &args, const Json &record, bool launch_held,
                    const Json *isolated_predecessor = nullptr) {
    namespace fs = std::filesystem;
    const auto scoped = native_machine_directory(args.root, args.profile, args.machine);
    const auto active = scoped / "active";
    const auto sessions = scoped / "sessions";
    const auto busy = [] {
        throw LocalizedError("SESSION_LOCK", "error.profile_busy");
    };

    for (const auto &path : os::ancestors(active)) {
        if (fs::is_symlink(fs::symlink_status(path)) ||
            (fs::exists(path) && os::reparse_point(path))) {
            busy();
        }
    }

    const auto local_path = active / (args.profile + ".launch.lock");
    const auto lease_created = [&] {
        return std::pair{
                fs::exists(fs::symlink_status(local_path)),
                !args.machine_path.empty() &&
                        fs::exists(fs::symlink_status(args.machine_path / ".voyemu-launch.lock"))};
    };
    const auto initial = lease_created();
    const auto confirm_idle = [&] {
        if (initial != lease_created() || machine_epoch_pending(args.machine_path)) {
            busy();
        }
    };
    std::optional<OperationLock> launch;
    std::optional<MachineLaunchLock> physical;

    if (!launch_held) {
        launch.emplace(local_path, false);
        physical.emplace(args.machine_path, false);
    }

    const OperationLock supervisor(active / (args.profile + ".supervisor.lock"), false);
    const MachineSupervisorLock guests(args.machine_path, false);
    guests.require_idle();

    if (!args.machine_path.empty()) {
        require_machine_restore_complete(args.machine_path);
        const auto activation = scoped / "activation.json";

        if (isolated_predecessor) {
            // This record can prove shutdown only. It must never select the new binding.
            if (read_private_json(activation) != *isolated_predecessor) {
                busy();
            }
        } else if (!record.is_null() || fs::exists(fs::symlink_status(activation))) {
            require_selected_activation(args, read_private_json(activation));
        } else if (fs::exists(fs::symlink_status(scoped / "android"))) {
            busy();
        }
    }

    if (record.is_null()) {
        if (args.machine_path.empty() ||
            !ordinary_native_launch_file(args.machine_path / "profile.json")) {
            throw VoyemuError("STATE_EXTENT", "invalid file");
        }

        if (fs::exists(fs::symlink_status(sessions)) &&
            (!os::owned_file_object(sessions, true).object || !fs::is_empty(sessions))) {
            busy();
        }

        (void)portable_profile_definition(args.root, args.profile, args.machine, args.machine_path);

        if (fs::symlink_status(active / (args.profile + ".json")).type() !=
            fs::file_type::not_found) {
            busy();
        }

        confirm_idle();

        return {{"ok", true},
                {"profile", args.profile},
                {"machine", args.machine.selector()},
                {"machine_seed", path_utf8(args.machine_path)},
                {"stopped", true},
                {"deliveries",
                 {{"android", {{"status", "not_started"}}}, {"qnx", {{"status", "not_started"}}}}}};
    }

    const auto id = record.at("session_id").get<std::string>();
    const auto directory = native_session_directory(args.root, args.profile, args.machine, id);
    const auto endpoint = record.at("endpoint").get<std::string>();
    const auto recorded = record.at("directory").get<std::string>();
    const bool foreign = same_wine_host_path(recorded, directory);

    if (!os::owned_file_object(sessions, true).object ||
        !os::owned_file_object(directory, true).object) {
        busy();
    }

    const auto owner = read_private_json(directory / "session-owner.json", 16384);
    auto terminal = read_private_json(directory / "runtime.json");

    if (owner.at("schema") != 1 || owner.at("session_id") != id ||
        owner.at("origin") != "voyemu-native-supervisor" || owner.value("creator_pid", 0) <= 0 ||
        owner.at("directory") != recorded || terminal.at("schema") != 1 ||
        !terminal.value("stopped", false) || terminal.at("session_id") != id ||
        terminal.at("endpoint") != endpoint ||
        (!foreign && !session_endpoint_gone(path_from_utf8(endpoint), id))) {
        busy();
    }

    if (!session_cleanup_complete(terminal) ||
        (!foreign && !finish_stopped_epoch(directory, id, path_from_utf8(endpoint), true,
                                           std::chrono::steady_clock::now()))) {
        busy();
    }

    if (active_record(args) != record ||
        read_private_json(directory / "runtime.json") != terminal) {
        busy();
    }

    if (!args.machine_path.empty()) {
        (void)portable_profile_definition(args.root, args.profile, args.machine, args.machine_path);
        terminal["machine_seed"] = path_utf8(args.machine_path);
    }

    confirm_idle();
    terminal["ok"] = true;

    return terminal;
}

voyemu::Json active_request(const Arguments &args, const voyemu::Json &op,
                            bool launch_held = false) {
    const auto active = native_current_active_directory(args.root, args.profile, args.machine);

    if (op.at("op") == "status" &&
        std::filesystem::symlink_status(active / (args.profile + ".json")).type() ==
                std::filesystem::file_type::not_found) {
        return stopped_status(args, nullptr, launch_held);
    }

    const auto record = active_record(args);
    const auto id = record.at("session_id").get<std::string>();

    if (!hex_text(id, 32) || record.at("schema") != 1 || record.at("profile") != args.profile ||
        record.at("endpoint").get<std::string>().empty()) {
        throw VoyemuError("SESSION_IDENTITY", "invalid active epoch");
    }

    const auto directory = native_session_directory(args.root, args.profile, args.machine, id);
    const auto recorded = record.at("directory").get<std::string>();
    const bool foreign = same_wine_host_path(recorded, directory);

    if (!foreign && path_from_utf8(recorded) != directory) {
        throw VoyemuError("SESSION_IDENTITY", "active session directory differs");
    }

    const auto terminal_status = [&](bool) -> std::optional<Json> {
        if (ordinary_native_launch_file(directory / "runtime.json") &&
            read_private_json(directory / "runtime.json").value("stopped", false)) {
            return stopped_status(args, record, launch_held);
        }

        return std::nullopt;
    };

    if (foreign) {
        if (op.at("op") == "status") {
            return stopped_status(args, record, launch_held);
        }

        throw LocalizedError("SESSION_LOCK", "error.other_host_session");
    }

    const auto verify = [&] {
        if (!args.machine_path.empty()) {
            require_machine_epoch(args.machine_path, directory);
        }

        if (active_record(args) != record) {
            throw VoyemuError("SESSION_IDENTITY", "active epoch changed");
        }
    };
    auto invoke = [&](voyemu::Json operation) {
        verify();
        session_detail::verify_control_endpoint(
                directory, id, path_from_utf8(record.at("endpoint").get<std::string>()));
        operation["schema"] = 1;
        operation["session_id"] = id;
        auto response = voyemu::request(record.at("endpoint").get<std::string>(), operation,
                                        operation.value("op", std::string{}) == "stop"
                                                ? voyemu::request_timeout_limit_ms("stop")
                                                : 10000);

        if (response.value("session_id", std::string{}) != id) {
            throw VoyemuError("SESSION_IDENTITY", "stale supervisor");
        }

        return response;
    };

    const auto live_status = [&] {
        auto current = invoke({{"op", "status"}});

        verify();

        if (!current.value("ok", false) || current.value("stopped", true) ||
            current.at("endpoint") != record.at("endpoint") ||
            (!args.machine_path.empty() &&
             !machine_session_matches(args.root, {args.machine_path, args.profile}, current))) {
            throw LocalizedError("MACHINE_SOURCE", "error.other_machine_active");
        }

        return current;
    };

    if (op.at("op") == "status") {
        return session_status(terminal_status, live_status);
    }

    if (!args.machine_path.empty()) {
        (void)live_status();
    }

    try {
        return invoke(op);
    } catch (const std::exception &failure) {
        // Never replay a mutation. The caller still fences the exact epoch and all leases.
        if (op.at("op") != "stop" || !session_ipc_interrupted(failure.what()) ||
            active_record(args) != record) {
            throw;
        }

        auto terminal = read_private_json(directory / "runtime.json");

        if (!terminal_epoch(terminal, record) || !session_cleanup_complete(terminal)) {
            throw;
        }

        terminal["ok"] = true;

        return terminal;
    }
}

void wait_stopped_epoch(const Arguments &args, const voyemu::Json &reply, bool foreign_host = false,
                        bool launch_held = false, bool bind_ownership = true) {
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

            if (!terminal_epoch(terminal, active)) {
                throw VoyemuError("SESSION_IDENTITY", "active session changed during stop");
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
                if (active_record(args) != active || active.at("endpoint") != path_utf8(endpoint) ||
                    read_private_json(directory / "runtime.json") != terminal) {
                    throw VoyemuError("SESSION_IDENTITY", "active epoch changed while stopping");
                }

                // The exclusive zone frames the scope readings: the expected scope is captured
                // only here, where a supervisor that is finishing its own teardown can no longer
                // change a receipt of the fenced epoch.
                const auto verify_scope = stopped_scope(args, active, foreign_host, bind_ownership);
                verify_scope();

                if (!session_cleanup_complete(terminal)) {
                    throw VoyemuError("SESSION_STOP_RESOURCES_UNKNOWN",
                                      "QNX cleanup not confirmed");
                }

                if (!foreign_host && args.command == "stop" &&
                    (!gone || machine_epoch_pending(args.machine_path))) {
                    recover_machine_epoch(args.root, args.machine, active, args.machine_path, [&] {
                        verify_scope();

                        return finish_explicit_stop(directory, id, endpoint, terminal, deadline,
                                                    verify_scope);
                    });

                    return;
                }

                std::optional<MachineLaunchLock> physical;

                if (!launch_held) {
                    physical.emplace(args.machine_path, false);
                }

                const MachineSupervisorLock guests(args.machine_path, false);
                guests.require_idle();

                if (gone && (foreign_host ||
                             finish_stopped_epoch(directory, id, endpoint, gone, deadline))) {
                    verify_scope();

                    if (active_record(args) != active ||
                        read_private_json(directory / "runtime.json") != terminal) {
                        throw VoyemuError("SESSION_IDENTITY", "terminal fence changed");
                    }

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

static void run_supervisor(Arguments &args, const std::filesystem::path &current_program,
                           std::string &endpoint);

int supervise(Arguments args, const std::filesystem::path &current_program) {
    const auto scope_name = path_utf8(args.session.parent_path().parent_path().filename());

    if (args.machine.selected && scope_name.starts_with(".run-")) {
        args.machine.execution = scope_name.substr(5);
    }

    if (args.root.empty() || args.session.empty() || !hex_text(args.token, 32) ||
        args.session !=
                native_session_directory(args.root, args.profile, args.machine, args.token)) {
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
    } else {
        const auto seed = args.root / "machines" / args.machine.name;

        if (ordinary_native_launch_file(seed / "runtime.json")) {
            args.machine_path = seed;
        }
    }

    if (args.machine.selected && args.machine_path.empty()) {
        throw VoyemuError("MACHINE_SOURCE", "missing supervisor machine");
    }

    const MachineSupervisorLock guests(args.machine_path);
    guests.claim(args.session);

    if (!args.machine_path.empty()) {
        require_machine_restore_complete(args.machine_path);
    }

    std::string endpoint;
    std::exception_ptr failure;
    try {
        run_supervisor(args, current_program, endpoint);
    } catch (...) {
        failure = std::current_exception();
    }

    // The server and Session (including their child handles) are already destroyed. A startup
    // failure may allow another attempt only after an equally strong terminal receipt.
    if (!args.machine_path.empty() && !endpoint.empty() &&
        session_endpoint_gone(path_from_utf8(endpoint), args.token)) {
        // A descendant may only release its cwd after our exit. Do not wait here: leave the
        // marker for explicit stop to finish under both leases after the supervisor exits.
        if (supervisor_resources_free(args.session)) {
            guests.finish(args.session, endpoint, read_private_json(args.session / "runtime.json"));
        }
    } else if (!failure && !args.machine_path.empty()) {
        throw VoyemuError("SESSION_LOCK", "supervisor endpoint remains");
    }

    if (failure) {
        std::rethrow_exception(failure);
    }

    return 0;
}

static void run_supervisor(Arguments &args, const std::filesystem::path &current_program,
                           std::string &endpoint) {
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
    endpoint = path_utf8(session.endpoint());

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

    if (!args.machine_path.empty()) {
        require_selected_activation(args, activation);

        if (path_from_utf8(activation.at("seed").get<std::string>()) != args.machine_path ||
            activation.at("manifest_sha256") != sha256_file(args.machine_path / "runtime.json")) {
            throw VoyemuError("MACHINE_SOURCE", "supervisor launch uses another manifest");
        }
    } else if (activation.contains("seed") ||
               activation.value("kind", "") == "runtime-configuration") {
        throw VoyemuError("MACHINE_SOURCE", "supervisor launch uses another machine");
    }

    bool cluster_available = true;
    std::function<void(Session::StoragePhase)> verify_storage;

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

        const auto proof = read_private_json(args.session / "machine-claimed.json", 4096);

        if (proof.contains("launch_storage") || pin.contains("launch_storage")) {
            const auto object = os::owned_file_object(selected.seed, true).object;

            if (!object) {
                explicit_start::busy(args);
            }

            args.launch_pin = MachinePathPin{*object, pin.at("manifest_sha256").get<std::string>()};
            verify_storage = [&args, selection, pin, proof](Session::StoragePhase phase) {
                require_machine_epoch(args.machine_path, args.session);

                if (pin != read_private_json(selection, 4096) ||
                    proof != read_private_json(args.session / "machine-handoff.json", 4096) ||
                    proof != read_private_json(args.session / "machine-claimed.json", 4096)) {
                    explicit_start::busy(args);
                }

                explicit_start::verify_storage(
                        args, pin, proof.at("launch_storage").get<std::string>(), phase);
            };
            verify_storage(Session::StoragePhase::selected);
            session.set_storage_guard(verify_storage);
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

    if (verify_storage) {
        verify_storage(Session::StoragePhase::running);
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
}

static std::optional<int> restart_command(Arguments &args, const Emit &emit) {
    const auto prepared = voyemu::profile_launch_directory(args.root, args.profile, args.machine);

    // Preflight must not rebind the disks of a live supervisor. Bind only after its release.
    if (!args.machine_path.empty()) {
        (void)portable_profile_definition(args.root, args.profile, args.machine, args.machine_path);
        const auto activation = read_private_json(prepared / "activation.json");
        require_selected_activation(args, activation);

        if (activation.at("manifest_sha256") != sha256_file(args.machine_path / "runtime.json")) {
            throw VoyemuError("MACHINE_SOURCE", "manifest changed before restart");
        }
    }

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

    wait_stopped_epoch(args, response, false, true);
    args.command = "start";

    return std::nullopt;
}

int session_command(const Arguments &args, const Emit &emit) {
    if (args.command == "stop") {
        if (!args.machine_path.empty() && !machine_epoch_pending(args.machine_path)) {
            const auto terminal = active_request(args, {{"op", "status"}});

            if (!terminal.value("stopped", false) || !session_cleanup_complete(terminal)) {
                throw VoyemuError("SESSION_STOP_RESOURCES_UNKNOWN", "terminal stop not proven");
            }

            emit(terminal);

            return 0;
        }

        if (const auto terminal = stop_without_supervisor(args)) {
            if (!session_cleanup_complete(*terminal)) {
                throw VoyemuError("SESSION_STOP_RESOURCES_UNKNOWN", "QNX cleanup not confirmed");
            }

            emit(*terminal);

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
    const StoppedMachineLock stopped(args.machine_path);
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
            (!foreign && !session_endpoint_gone(path_from_utf8(endpoint), id))) {
            busy();
        }

        if (!session_cleanup_complete(terminal) ||
            (!foreign && !finish_stopped_epoch(directory, id, path_from_utf8(endpoint), true,
                                               std::chrono::steady_clock::now()))) {
            busy();
        }
    };
    const auto result = machine_snapshot(args.root, args.machine, args.machine_path,
                                         args.snapshot_name, args.command == "restore",
                                         verify_stopped);
    emit(result);

    return result.at("status") == "rolled_back" ? 4 : 0;
}

// A local route is only a hint. It cannot supersede an unfinished Wine session of
// the same physical installation, even if the other host left no usable epoch.
static bool foreign_predecessor(const Arguments &args, bool foreign_route = false) {
    const auto base = explicit_start::scope(args);
    Json prior;
    std::string id;
    std::optional<OperationLock> admission;
    const auto ambiguous = [&] {
        if (foreign_route) {
            throw LocalizedError("SESSION_LOCK", "error.other_host_session");
        }

        return false;
    };

    try {
        if (!explicit_start::present(base)) {
            return false;
        }

        if (!os::owned_file_object(base, true).object ||
            !os::owned_file_object(base / "active", true).object) {
            return ambiguous();
        }

        prior = active_record(args);
        id = prior.at("session_id").get<std::string>();

        if (!hex_text(id, 32) || !same_wine_host_path(prior.at("directory").get<std::string>(),
                                                      base / "sessions" / id)) {
            return ambiguous();
        }
    } catch (const Json::exception &) {
        return ambiguous();
    } catch (const VoyemuError &failure) {
        if (failure.code() == "STATE_EXTENT" || failure.code() == "STATE_PATH" ||
            failure.code() == "STATE_OWNER") {
            return ambiguous();
        }

        throw;
    }

    // Never contact a foreign endpoint. Only a consistent terminal, owner and idle
    // leases allow the normal host rebind to proceed.
    try {
        const auto activation = read_private_json(base / "activation.json");
        const auto seed = activation.at("seed").get<std::string>();

        if (!same_wine_host_path(seed, args.machine_path) && seed != path_utf8(args.machine_path)) {
            return ambiguous();
        }

        require_activation_identity(args, activation);
        const auto digest = activation.at("manifest_sha256").get<std::string>();

        if (prior.at("schema") != 1 || prior.at("profile") != args.profile ||
            prior.at("endpoint").get<std::string>().empty() || !hex_text(digest, 64)) {
            explicit_start::busy(args);
        }

        const bool reusable = !foreign_route &&
                              digest == explicit_start::required_pin(args).manifest;

        if (!reusable) {
            admission.emplace(base / "active" / (args.profile + ".launch.lock"), false);
        }

        const auto directory = base / "sessions" / id;

        if (!os::owned_file_object(base / "sessions", true).object ||
            !os::owned_file_object(directory, true).object) {
            explicit_start::busy(args);
        }

        const auto selection = directory / "machine-selection.json";

        // Legacy canonical same-build sessions can lack a selection. For an isolated
        // predecessor require independent evidence of exactly which machine stopped.
        if (!reusable || explicit_start::present(selection)) {
            const auto selected = read_private_json(selection, 4096);

            if (selected.at("seed") != seed || selected.at("machine") != args.machine.selector() ||
                selected.at("manifest_sha256") != digest) {
                explicit_start::busy(args);
            }
        }

        (void)stopped_status(args, prior, true, reusable ? nullptr : &activation);

        return reusable;
    } catch (const std::exception &) {
        throw LocalizedError("SESSION_LOCK", "error.other_host_session");
    }
}

// Older hosts hash their own spelling of the seed. Derive the other host's hint and
// execution key locally, without scanning history, adopting its route or performing IPC.
static void fence_foreign_route(const Arguments &args) {
    const auto check = [&](const std::string &seed) {
        const auto key = [&](std::string_view nonce) {
            return explicit_start::execution_key(seed, args.profile, nonce);
        };
        const auto route = native_runtime_directory(args.root) / (".route-" + key({}) + ".json");

        if (!explicit_start::present(route)) {
            return;
        }

        try {
            const auto record = read_private_json(route, 4096);
            const auto nonce = record.at("nonce").get<std::string>();

            if (record.at("schema") != 1 || !hex_text(nonce, 32)) {
                explicit_start::busy(args);
            }

            auto other = args;
            other.machine.execution = key(nonce);
            (void)foreign_predecessor(other, true);
        } catch (const std::exception &) {
            throw LocalizedError("SESSION_LOCK", "error.other_host_session");
        }
    };

    check_foreign_seed_paths(args.machine_path, check);
}

int start_command(Arguments &args, const Emit &emit) {
    std::optional<OperationLock> lock;
    const auto lock_scope = [&] {
        lock.emplace(native_current_active_directory(args.root, args.profile, args.machine) /
                     (args.profile + ".launch.lock"));
    };

    if (args.private_start || args.machine_path.empty()) {
        lock_scope();
    }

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

    std::optional<MachineLaunchLock> launch;
    std::optional<MachineSupervisorLock> guests;
    bool live = false;
    Json storage = Json::object();
    std::string route_nonce;
    // Capture policy before restart_command changes the verb. A pin alone grants no authority.
    const bool select_scope = args.launch_pin && args.command == "start" && !args.refresh_host;

    // A private start pins an installed machine but never selects an execution scope.
    if (args.private_start && !args.machine_path.empty()) {
        (void)inspect_machine_path(args.machine_path, &args.launch_pin.emplace());
    }

    // A rejected scenario must not create a lock in the seed. Check again under the lease.
    if (args.resume && (args.multimedia || args.cluster)) {
        if (lock) {
            (void)startup_vehicle_state(args);
        } else if (!select_scope || !machine_epoch_pending(args.machine_path)) {
            auto preview = args;

            if (!try_resolve_execution(preview)) {
                // A malformed hint would force a new, empty execution. Never borrow the
                // canonical scenario or create shared lock files just to reject that restore.
                throw VoyemuError("VEHICLE_STARTUP",
                                  "saved scenario missing: invalid execution hint");
            }

            (void)startup_vehicle_state(preview);
        }
    }

    try {
        launch.emplace(args.machine_path);
        const bool resolved = lock || try_resolve_execution(args);

        if (!resolved && !select_scope) {
            explicit_start::busy(args);
        }

        if (args.launch_pin) {
            explicit_start::unchanged(args);
        }

        const bool pending = args.launch_pin && machine_epoch_pending(args.machine_path);

        if (args.launch_pin && !pending) {
            fence_foreign_route(args);
        }

        if (select_scope) {
            live = pending;

            if (!live && !args.machine.execution.empty()) {
                auto installation = args;
                installation.machine.execution.clear();
                (void)foreign_predecessor(installation);
            }

            if (!live && foreign_predecessor(args) && resolved) {
                lock_scope();

                if (!foreign_predecessor(args)) {
                    explicit_start::busy(args);
                }
            } else if (!live) {
                guests.emplace(args.machine_path);
                guests->require_idle();
                require_machine_restore_complete(args.machine_path);
                auto history = resolved ? explicit_start::history(args)
                                        : explicit_start::History::isolate;

                if (history == explicit_start::History::isolate) {
                    route_nonce = random_token();
                    args.machine.execution = explicit_start::execution_key(args, route_nonce);

                    if (explicit_start::present(explicit_start::scope(args))) {
                        explicit_start::busy(args);
                    }

                    history = explicit_start::History::fresh;
                }

                storage = explicit_start::disks(args);
                lock_scope();

                // Another path with the same basename may have won its local scope.
                if (explicit_start::history(args) != history) {
                    explicit_start::busy(args);
                }

                if (history == explicit_start::History::stopped) {
                    guests.reset(); // the normal terminal fence takes this lease itself
                }
            }
        }
    } catch (const LocalizedError &) {
        throw;
    } catch (const VoyemuError &failure) {
        if (args.launch_pin && failure.code() == "SESSION_LOCK") {
            explicit_start::busy(args);
        }

        throw;
    }

    if (!lock && !live) {
        lock_scope();
    }

    // Resolve again under admission before restart can retire the live session.
    if (!select_scope && args.resume && (args.multimedia || args.cluster)) {
        (void)startup_vehicle_state(args);
    }

    if (args.command == "restart") {
        require_machine_restore_complete(args.machine_path);

        if (const auto failed = restart_command(args, emit)) {
            return *failed;
        }
    }

    auto record = voyemu::native_current_active_directory(args.root, args.profile, args.machine) /
                  (args.profile + ".json");
    Json existing = Json::object();

    if (live) {
        // An unfinished epoch is never a reason to fall through to a second launch.
        try {
            const auto active = active_record(args);
            explicit_start::verify_live(args, active);
            existing = request(
                    active.at("endpoint").get<std::string>(),
                    {{"schema", 1}, {"op", "status"}, {"session_id", active.at("session_id")}},
                    10000);
            explicit_start::verify_live(args, active, &existing);
        } catch (const Json::exception &) {
            explicit_start::busy(args);
        } catch (const VoyemuError &failure) {
            if (failure.code() == "MACHINE_DISK_CONFLICT") {
                throw;
            }

            explicit_start::busy(args);
        }
    } else if (!select_scope && std::filesystem::exists(std::filesystem::symlink_status(record))) {
        // Do not race the supervisor retiring its marker after a window close. The live
        // request checks the epoch before IPC; a stopped predecessor must release both
        // supervisor leases and its marker in wait_stopped_epoch below.
        try {
            existing = active_request(args, {{"op", "status"}}, true);
        } catch (const std::exception
                         &) { /* Ignored: an unreachable session has no status to report. */
        }
    }

    if (existing.value("ok", false) && !existing.value("stopped", true)) {
        if (!args.machine_path.empty()) {
            const auto id = existing.at("session_id").get<std::string>();
            require_machine_epoch(
                    args.machine_path,
                    native_session_directory(args.root, args.profile, args.machine, id));
        }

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
    if (std::filesystem::exists(std::filesystem::symlink_status(record))) {
        const auto prior = active_record(args);
        const auto id = prior.at("session_id").get<std::string>();

        if (!hex_text(id, 32) || prior.at("schema") != 1 || prior.at("profile") != args.profile) {
            throw VoyemuError("SESSION_IDENTITY", "invalid previous epoch");
        }

        const auto previous_directory = voyemu::native_session_directory(args.root, args.profile,
                                                                         args.machine, id);
        const auto terminal_file = previous_directory / "runtime.json";
        const auto recorded_directory = prior.at("directory").get<std::string>();
        const bool foreign_host = voyemu::same_wine_host_path(recorded_directory,
                                                              previous_directory);
        const std::filesystem::path prior_directory = path_from_utf8(recorded_directory);

        if (!foreign_host && prior_directory != previous_directory) {
            throw VoyemuError("SESSION_IDENTITY", "previous session directory differs");
        }

        if (!voyemu::ordinary_native_launch_file(terminal_file)) {
            throw VoyemuError("SESSION_IDENTITY", "previous session has no terminal record");
        }

        const auto terminal = voyemu::read_private_json(terminal_file);

        if (!terminal.value("stopped", false)) {
            throw LocalizedError("SESSION_LOCK",
                                 foreign_host ? "error.other_host_session" : "error.profile_busy");
        }

        const auto owner = voyemu::read_private_json(previous_directory / "session-owner.json",
                                                     4096);
        const auto owner_directory = path_from_utf8(owner.at("directory").get<std::string>());
        const bool same_directory = owner_directory == prior_directory;

        if (terminal.at("schema") != 1 || owner.at("schema") != 1 ||
            terminal.at("session_id") != id || terminal.at("endpoint") != prior.at("endpoint") ||
            prior.at("endpoint").get<std::string>().empty() || owner.at("session_id") != id ||
            !same_directory || owner.value("origin", std::string{}) != "voyemu-native-supervisor" ||
            owner.value("creator_pid", 0) <= 0) {
            throw VoyemuError("SESSION_IDENTITY", "previous terminal epoch ownership differs");
        }

        // The stopped predecessor is fenced by its own consistent records: its automation
        // ownership must not match the new caller, only prove the epoch ended untouched.
        // A host refresh keeps adopting the prior owned session identity.
        wait_stopped_epoch(args, terminal, foreign_host, true, args.refresh_host);
    } else if (!args.machine_path.empty()) {
        const auto sessions = record.parent_path().parent_path() / "sessions";

        if (std::filesystem::exists(std::filesystem::symlink_status(sessions)) &&
            (!os::owned_file_object(sessions, true).object ||
             !std::filesystem::is_empty(sessions))) {
            throw VoyemuError("SESSION_IDENTITY", "session history without active record");
        }
    }

    { const OperationLock stopped(record.parent_path() / (args.profile + ".supervisor.lock")); }

    if (!guests) {
        guests.emplace(args.machine_path);
    }

    guests->require_idle();

    // Reject an invalid explicit scenario before binding can rewrite host configuration.
    if (args.resume && (args.multimedia || args.cluster)) {
        (void)startup_vehicle_state(args);
    }

    const auto bind = [&] {
        if (args.launch_pin) {
            explicit_start::unchanged(args);
            storage = explicit_start::disks(args, storage);
        }

        voyemu::bind_machine_configuration(args.root, args.profile, args.machine, args.machine_path,
                                           voyemu::os::executable_path(), args.multimedia,
                                           args.cluster);

        if (args.launch_pin) {
            explicit_start::unchanged(args);
            storage = explicit_start::disks(args, storage);

            if (!explicit_start::configuration(args)) {
                explicit_start::busy(args);
            }
        }
    };

    if (!args.machine_path.empty()) {
        bind();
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
        std::string reserved;

        if (args.machine.selected) {
            const auto activation = voyemu::read_private_json(prepared / "activation.json");
            Json pin{{"machine", args.machine.selector()},
                     {"seed", path_utf8((args.machine_path.empty()
                                                 ? args.root / "machines" / args.machine.name
                                                 : args.machine_path))},
                     {"manifest_sha256", activation.at("manifest_sha256")}};

            if (args.launch_pin) {
                const auto &object = args.launch_pin->object;
                pin["machine_object"] = Json::array({object.volume, object.index});
                reserved = explicit_start::storage_pin(args, storage);
                pin["launch_storage"] = reserved;
                pin["launch_multimedia"] = args.multimedia;
                pin["launch_cluster"] = args.cluster;
                pin["launch_disks"] = storage;
            }

            write_private_json(session / "machine-selection.json", pin);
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

        if (!args.machine_path.empty()) {
            if (args.launch_pin) {
                const auto pin = read_private_json(session / "machine-selection.json", 4096);
                explicit_start::verify_storage(args, pin, reserved,
                                               Session::StoragePhase::selected);

                if (!route_nonce.empty()) {
                    write_private_json(explicit_start::route(args),
                                       {{"schema", 1}, {"nonce", route_nonce}});
                }
            }

            guests->reserve(session);
            guests.reset();
        }

        auto child = voyemu::ChildProcess::launch(spec);
        authorize_machine_supervisor(args.machine_path, session, child.pid(), reserved);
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
                bool checking_owner = false;
                try {
                    auto active = active_record(args);

                    if (active.at("session_id").get<std::string>() == token &&
                        active.at("schema") == 1 && active.at("profile") == args.profile &&
                        path_from_utf8(active.at("directory").get<std::string>()) == session) {
                        checking_owner = true;

                        if (args.launch_pin) {
                            explicit_start::verify_live(args, active, nullptr, reserved);
                        } else {
                            session_detail::verify_control_endpoint(
                                    session, token,
                                    path_from_utf8(active.at("endpoint").get<std::string>()));
                        }

                        checking_owner = false;
                        auto response = voyemu::request(active.at("endpoint").get<std::string>(),
                                                        {{"op", "status"}, {"session_id", token}},
                                                        500);

                        if (args.launch_pin && response.value("ok", false)) {
                            checking_owner = true;
                            explicit_start::verify_live(args, active, &response, reserved);
                        }

                        if (response.value("ok", false) && !response.value("stopped", true) &&
                            response.at("session_id") == token &&
                            response.at("endpoint") == active.at("endpoint") &&
                            (args.machine_path.empty() ||
                             machine_session_matches(args.root, {args.machine_path, args.profile},
                                                     response)) &&
                            active_record(args) == active) {
                            if (!args.machine_path.empty()) {
                                require_machine_epoch(args.machine_path, session);
                            }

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

                            // The human start hint repeats the machine's own adbd port; adb itself
                            // is never started here.
                            if (android.contains("owned_adb")) {
                                output["android_owned_adb"] = android.at("owned_adb");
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
                    if (checking_owner && !ready && args.launch_pin) {
                        require_machine_epoch(args.machine_path, session);
                        stop_starting_supervisor(child, session, std::chrono::seconds(60));
                    }

                    if (ready || checking_owner) {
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

        guests.emplace(args.machine_path);
        guests->require_idle();
        bind();
    }
}
} // namespace voyemu::cli

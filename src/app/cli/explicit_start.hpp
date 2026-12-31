#pragma once
#include "cli_session_host.hpp"
#include "machine_lock.hpp"
#include "machine_snapshot.hpp"
#include "ordinary_path.hpp"
#include "os/process.hpp"
#include "portable_runtime.hpp"
#include "quickboot.hpp"
#include "session_internal.hpp"
#include "session_terminal.hpp"

namespace voyemu::cli::explicit_start {
namespace fs = std::filesystem;

inline bool present(const fs::path &path) {
    return fs::symlink_status(path).type() != fs::file_type::not_found;
}

// Only a nonce is persisted, never a target path. A stopped machine's last execution can
// be found without walking history. A live lease takes precedence over this local hint.
inline std::string execution_key(std::string_view seed, std::string_view profile,
                                 std::string_view nonce) {
    return sha256_bytes(Json::array({seed, profile, nonce}).dump());
}

inline std::string execution_key(const Arguments &args, std::string_view nonce) {
    return execution_key(path_utf8(args.machine_path), args.profile, nonce);
}

inline fs::path route(const Arguments &args) {
    return native_runtime_directory(args.root) / (".route-" + execution_key(args, {}) + ".json");
}

inline fs::path scope(const Arguments &args) {
    return native_machine_directory(args.root, args.profile, args.machine);
}

[[noreturn]] inline void busy(const Arguments &args) {
    throw LocalizedError("SESSION_LOCK", "error.machine_busy",
                         {{"path", path_utf8(args.machine_path)}});
}

inline const MachinePathPin &required_pin(const Arguments &args) {
    if (!args.launch_pin) {
        busy(args);
    }

    return *args.launch_pin;
}

inline void unchanged(const Arguments &args) {
    MachinePathPin current;
    const auto selected = inspect_machine_path(args.machine_path, &current);

    if (selected.profile != args.profile || selected.seed != args.machine_path ||
        machine_path_name(args.root, selected) != args.machine.name ||
        current != required_pin(args)) {
        throw LocalizedError("MACHINE_SOURCE", "error.machine_changed",
                             {{"path", path_utf8(args.machine_path)}});
    }
}

inline bool matches(const Arguments &args, const Json &record) {
    const auto &object = required_pin(args).object;

    return (!record.contains("machine_object") ||
            record.at("machine_object") == Json::array({object.volume, object.index})) &&
           record.at("machine") == args.machine.selector() &&
           record.at("seed") == path_utf8(args.machine_path) &&
           record.at("manifest_sha256") == required_pin(args).manifest;
}

inline bool bound(const Arguments &args) {
    const auto activation = read_private_json(scope(args) / "activation.json");

    return matches(args, activation) && activation.at("schema") == 1 &&
           activation.at("kind") == "runtime-configuration" &&
           activation.at("profile") == args.profile;
}

// An Android-only machine can retain a stale cluster cache across a host switch.
// It cannot open QNX storage. Live repeats use the actual launch scope here.
inline bool cluster_configuration(const Arguments &args) {
    return args.cluster ||
           read_private_json(args.machine_path / "runtime.json", 128 * 1024).contains("qnx");
}

// Never use an unchecked cached launch to open another machine's writable disks.
inline bool configuration(const Arguments &args) {
    const auto base = scope(args);

    if (!bound(args)) {
        return false;
    }

    const auto data = args.machine_path / "android";

    if (present(base / "android-launch.json")) {
        const auto launch = read_private_json(base / "android-launch.json");
        const auto config = path_from_utf8(launch.at("config_template").get<std::string>());

        if (launch.at("machine") != path_utf8(data) || launch.at("base") != path_utf8(data) ||
            config.parent_path() != base || !os::owned_file_object(config, false).object ||
            (launch.contains("frontend") &&
             launch.at("frontend").at("state") != path_utf8(base / "state/placement.json"))) {
            return false;
        }

        const auto &options = launch.at("args");

        if (!options.is_array()) {
            return false;
        }

        for (std::size_t i = 0; i < options.size(); ++i) {
            const auto option = options.at(i).get<std::string>();
            const auto key = option.substr(0, option.find('='));

            if (key == "-system" || key == "-vendor") {
                if (key != option ||
                    options.at(++i) != path_utf8(data / (key.substr(1) + ".img"))) {
                    return false;
                }
            } else if (key == "-data" || key == "-datadir" || key == "-sysdir" || key == "-cache" ||
                       key == "-encryption-key" || key == "-qemu" || key == "-sdcard") {
                return false;
            }
        }
    }

    if (present(base / "cluster-launch.json") && cluster_configuration(args)) {
        const auto cluster = read_private_json(base / "cluster-launch.json");
        const auto storage = cluster.value("persistent_storage", Json::object());

        if (!storage.empty() &&
            (storage.at("system") !=
                     path_utf8(args.machine_path / "qnx/sysla-gpt-ramdisk-v3.img") ||
             storage.at("userdata") != path_utf8(args.machine_path / "qnx/userdata-qnx6.img"))) {
            return false;
        }
    }

    return true;
}

enum class History {
    fresh,
    stopped,
    isolate
};

// This is only a passive classification. Even a matching terminal still goes through the
// normal process/resource fence. Inconsistent history grants no authority to contact or stop it.
inline History history(const Arguments &args) {
    const auto base = scope(args);

    if (!present(base)) {
        return History::fresh;
    }

    if (!os::owned_file_object(base, true).object) {
        return History::isolate;
    }

    for (const auto *name : {"active", "sessions", "android", "state"}) {
        if (present(base / name) && !os::owned_file_object(base / name, true).object) {
            return History::isolate;
        }
    }

    const auto active = base / "active";
    const auto record = active / (args.profile + ".json");
    try {
        if (!present(record)) {
            if (present(base / "sessions") && !fs::is_empty(base / "sessions")) {
                return History::isolate;
            }

            if (present(base / "activation.json")) {
                return configuration(args) && !present(base / "android") ? History::fresh
                                                                         : History::isolate;
            }

            for (const auto &entry : fs::directory_iterator(base)) {
                if (entry.path() != active && entry.path() != base / "state") {
                    return History::isolate;
                }
            }

            if (present(active)) {
                for (const auto &entry : fs::directory_iterator(active)) {
                    if (entry.path() != active / (args.profile + ".launch.lock") &&
                        entry.path() != active / (args.profile + ".supervisor.lock")) {
                        return History::isolate;
                    }
                }
            }

            return History::fresh;
        }

        const auto prior = active_record(args);
        const auto id = prior.at("session_id").get<std::string>();

        if (!hex_text(id, 32) || prior.at("schema") != 1 || prior.at("profile") != args.profile ||
            !configuration(args)) {
            return History::isolate;
        }

        const auto directory = base / "sessions" / id;

        if (prior.at("directory") != path_utf8(directory) ||
            !os::owned_file_object(directory, true).object ||
            prior.at("endpoint") !=
                    path_utf8(session_detail::session_control_endpoint(directory, id)) ||
            !matches(args, read_private_json(directory / "machine-selection.json", 4096))) {
            return History::isolate;
        }

        const auto owner = read_private_json(directory / "session-owner.json", 4096);
        const auto terminal = read_private_json(directory / "runtime.json");

        if (owner.at("schema") != 1 || owner.at("session_id") != id ||
            owner.at("directory") != prior.at("directory") ||
            owner.at("origin") != "voyemu-native-supervisor" ||
            owner.at("creator_pid").get<std::int64_t>() <= 1 || terminal.at("schema") != 1 ||
            !terminal_epoch(terminal, prior) || !session_cleanup_complete(terminal)) {
            return History::isolate;
        }

        stopped_scope(args, prior, false, false)();

        return History::stopped;
    } catch (const Json::exception &) {
        return History::isolate;
    } catch (const VoyemuError &failure) {
        const auto code = failure.code();

        if (code == "STATE_EXTENT" || code == "STATE_PATH" || code == "STATE_OWNER" ||
            code == "SESSION_STOP_IDENTITY_UNKNOWN") {
            return History::isolate;
        }

        throw;
    }
}

[[noreturn]] inline void disk_conflict(const fs::path &file) {
    throw LocalizedError("MACHINE_DISK_CONFLICT", "error.machine_disk",
                         {{"path", path_utf8(file)}});
}

// Check the actual storage roles, not file names from old launch records. The only second
// hard link allowed is the exact Windows SDK alias inside this execution scope.
inline Json disks(const Arguments &args, const Json &before = Json::object(),
                  bool avd_prepared = false) {
    const auto &seed = args.machine_path;
    const auto content = scope(args) / "android";
    const auto manifest = read_private_json(seed / "runtime.json", 128 * 1024);
    Json result = Json::object();
    const auto check = [&](const fs::path &file, bool alias = false) {
        const auto role = file.parent_path() == content ? "runtime/" + path_utf8(file.filename())
                                                        : path_utf8(file.lexically_relative(seed));
        ordinary_path(
                file,
                [&](bool ok, const char *) {
                    if (!ok) {
                        disk_conflict(file);
                    }
                },
                PathForm::Normalized, "disk path", "linked disk", PathLinks::Reparse);

        if (!present(file)) {
            if ((alias && avd_prepared) || before.contains(role)) {
                disk_conflict(file);
            }

            return;
        }

        if (!fs::is_regular_file(file)) {
            disk_conflict(file);
        }

        const auto link = content / file.filename();
        const bool paired = os::host_windows && alias &&
                            fs::is_regular_file(fs::symlink_status(link)) &&
                            !os::reparse_point(link) && fs::equivalent(file, link);

        // Preparation can legitimately retarget a previous system generation. Once prepared,
        // the SDK's datadir must point directly to the pinned object, not a chain or a copy.
        if (alias && avd_prepared && !paired) {
            std::error_code error;

            if (fs::read_symlink(link, error) != file || error ||
                !session_detail::owned_symlink(link) || !fs::equivalent(file, link, error)) {
                disk_conflict(link);
            }
        }

        if (fs::hard_link_count(file) != (paired ? 2u : 1u)) {
            disk_conflict(file);
        }

        if (os::host_windows && alias) {
            // AVD preparation can add the one SDK hard link. Pin the same file ID either way.
            const auto stamp = cache_file_identity(file, paired ? 2 : 1);
            result[role] = Json::array(
                    {stamp.at("volume"), stamp.at("index_high"), stamp.at("index_low")});
        } else {
            const auto object = os::owned_file_object(file, false).object;

            if (!object) {
                disk_conflict(file);
            }

            result[role] = Json::array({object->volume, object->index});
        }

        if (before.contains(role) && result.at(role) != before.at(role)) {
            disk_conflict(file);
        }
    };

    if (args.multimedia) {
        const auto &android = manifest.at("android");
        const auto system = seed / portable_system_image_file(android.at("images").at("system.img"),
                                                              android.at("api").get<unsigned>());
        const auto data = seed / "android";

        if (avd_prepared) {
            const auto launch = read_private_json(scope(args) / "android-launch.json");
            const auto binding = android_system_binding(launch);

            if (binding.raw != system || binding.overlay != fs::path(system).concat(".qcow2") ||
                !os::owned_file_object(content, true).object) {
                disk_conflict(content);
            }

            // -avd also resolves a locator, independently of the explicit -datadir.
            const auto owner = read_private_json(args.session / "session-owner.json", 16384);
            const auto generation =
                    owner.at("android_processes").at("generation").get<std::uint64_t>();
            const auto home = session_detail::android_avd_home(args.session, generation);
            const auto name = path_from_utf8(launch.at("avd_name").get<std::string>() + ".ini");

            if (!generation || name.has_parent_path() ||
                !os::owned_file_object(home, true).object) {
                disk_conflict(home);
            }

            const auto locator = os::read_owned_file(home / name, 65536);

            if (locator.status != os::OwnedFile::Status::read ||
                locator.bytes != session_detail::android_avd_locator(
                                         content, launch.contains("diagnostic_native"),
                                         launch.value("api", 28u))) {
                disk_conflict(home / name);
            }
        }

        for (const auto &file :
             {system, data / "vendor.img", data / "userdata-qemu.img", data / "encryptionkey.img",
              data / "cache.img", content / "cache.img"}) {
            check(file, file == system || file.filename() == "vendor.img" ||
                                file.filename() == "encryptionkey.img");
            check(fs::path(file).concat(".qcow2"),
                  file == system || file.filename() == "vendor.img");
        }

        if (present(data / "machine.json") && !present(data / "userdata-qemu.img.qcow2") &&
            !machine_restore_cold(seed, MachineGuest::android)) {
            disk_conflict(data / "userdata-qemu.img.qcow2");
        }
    }

    if (args.cluster && manifest.at("qnx").contains("persistence")) {
        check(seed / "qnx/sysla-gpt-ramdisk-v3.img");
        check(seed / "qnx/userdata-qnx6.img");
    }

    return result;
}

inline std::string storage_pin(const Arguments &args, const Json &storage) {
    const auto &object = required_pin(args).object;
    Json inputs = Json::array({object.volume, object.index, required_pin(args).manifest,
                               args.multimedia, args.cluster, storage});

    for (const auto *name : {"activation.json", "android-launch.json", "cluster-launch.json"}) {
        const auto file = scope(args) / name;

        if (present(file) &&
            (std::string_view(name) != "cluster-launch.json" || cluster_configuration(args))) {
            inputs.push_back(read_private_json(file));
        }
    }

    return sha256_bytes(inputs.dump());
}

inline void verify_storage(const Arguments &args, const Json &pin, const std::string &reserved,
                           Session::StoragePhase phase) {
    unchanged(args);
    const auto &before = pin.at("launch_disks");
    auto current = disks(args, before, phase != Session::StoragePhase::selected);

    if (phase == Session::StoragePhase::running) {
        // The SDK may create an absent local cache. An existing cache may not be exchanged.
        for (const auto *key : {"runtime/cache.img", "runtime/cache.img.qcow2"}) {
            if (!before.contains(key)) {
                current.erase(key);
            }
        }
    }

    if (!matches(args, pin) || !configuration(args) || before != current ||
        pin.at("launch_storage") != reserved || storage_pin(args, current) != reserved) {
        disk_conflict(args.machine_path);
    }
}

inline void verify_live(const Arguments &args, const Json &active, const Json *response = nullptr,
                        const std::string &reserved = {}) {
    unchanged(args);
    const auto id = active.at("session_id").get<std::string>();

    if (!hex_text(id, 32) || active.at("schema") != 1 || active.at("profile") != args.profile) {
        busy(args);
    }

    const auto directory = native_session_directory(args.root, args.profile, args.machine, id);
    require_machine_epoch(args.machine_path, directory);
    const auto endpoint = session_detail::session_control_endpoint(directory, id);
    const auto owner = read_private_json(directory / "session-owner.json", 16384);
    const auto proof = read_private_json(directory / "machine-claimed.json", 4096);
    const auto pin = read_private_json(directory / "machine-selection.json", 4096);
    const auto pid = owner.at("creator_pid").get<std::int64_t>();
    const auto start = os::process_start_identity(pid);

    if (active.at("directory") != path_utf8(directory) ||
        active.at("endpoint") != path_utf8(endpoint) || owner.at("schema") != 1 ||
        owner.at("session_id") != id || owner.at("directory") != active.at("directory") ||
        owner.at("origin") != "voyemu-native-supervisor" || pid <= 1 || !start || start->empty() ||
        proof.at("seed") != path_utf8(args.machine_path) || proof.at("child").at("pid") != pid ||
        proof.at("child").at("start") != *start || !bound(args) || !matches(args, pin) ||
        proof != read_private_json(directory / "machine-handoff.json", 4096) ||
        active_record(args) != active) {
        busy(args);
    }

    // A repeat may omit scope switches. Verify the disks of the actual launch, not the
    // defaults of this invocation. Missing receipts cannot prove physical identity.
    auto launched = args;
    launched.session = directory;
    launched.multimedia = pin.at("launch_multimedia").get<bool>();
    launched.cluster = pin.at("launch_cluster").get<bool>();
    const auto claimed = proof.at("launch_storage").get<std::string>();

    if (!reserved.empty() && reserved != claimed) {
        disk_conflict(args.machine_path);
    }

    verify_storage(launched, pin, claimed, Session::StoragePhase::running);
    session_detail::verify_control_endpoint(directory, id, endpoint);

    if (response &&
        (!response->value("ok", false) || response->value("stopped", true) ||
         response->at("session_id") != id || response->at("endpoint") != active.at("endpoint") ||
         response->at("machine") != args.machine.selector() ||
         response->at("machine_seed") != path_utf8(args.machine_path) ||
         response->at("machine_manifest_sha256") != required_pin(args).manifest)) {
        busy(args);
    }
}
} // namespace voyemu::cli::explicit_start

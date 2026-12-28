#include "machine_lock.hpp"
#include "os/orphan_scope_posix.hpp"
#include "session.hpp"
#include "session_recovery.hpp"
#include "session_terminal.hpp"
namespace voyemu::api {
StoppedAndroidLease::StoppedAndroidLease(const std::filesystem::path &root,
                                         const std::string &profile,
                                         const MachineIdentity &machine_scope,
                                         const std::string &id, const std::string &ownership,
                                         Purpose)
    : root_(root), profile_(profile), id_(id), ownership_(ownership) {
    check_epoch(profile, machine_scope, id, ownership);
    throw VoyemuError("HOST_RECOVERY_UNSUPPORTED", "Windows host-only recovery required");
}

StoppedAndroidLease::~StoppedAndroidLease() = default;

bool StoppedAndroidLease::endpoint_absent(const std::filesystem::path &endpoint) {
    return std::filesystem::symlink_status(endpoint).type() ==
           std::filesystem::file_type::not_found;
}

void StoppedAndroidLease::verify_host_absence() const {}

void StoppedAndroidLease::verify() const {}

std::optional<Json> recover_stopped_supervisor(const std::filesystem::path &root,
                                               const std::string &profile,
                                               const MachineIdentity &machine, const Json &record,
                                               const std::string &ownership,
                                               const std::filesystem::path &active_directory,
                                               bool failed_stop) {
    // The session receipts decide what remains to stop.
    const auto supervisor_lock = active_directory / (profile + ".supervisor.lock");

    // An owned stale socket is retired only after its identity and refusal proof.
    if (!file_lock_released(supervisor_lock)) {
        return std::nullopt;
    }

    const auto read = [&] {
        session_detail::require_orphan(
                active_directory == native_current_active_directory(root, profile, machine) &&
                !ownership.empty());

        return session_detail::read_orphan_scope(root, profile, machine, record, ownership,
                                                 std::nullopt);
    };
    const FileLock launch(active_directory / (profile + ".launch.lock")),
            supervisor(supervisor_lock);

    // Both leases are held, so the exclusive zone of the recovery frames the scope readings: the
    // expected scope is captured where a finished supervisor can no longer change any record.
    const auto expected = read();

    const auto directory = std::filesystem::path(record.at("directory").get<std::string>());

    if (failed_stop && !terminal_epoch(read_private_json(directory / "runtime.json"), record)) {
        return std::nullopt;
    }

    return recover_machine_epoch(root, machine, record, {}, [&] {
        return session_detail::with_orphan_scope(expected, read, [&] {
            return stop_orphaned_session(record.at("directory").get<std::string>(),
                                         record.at("session_id").get<std::string>(),
                                         record.at("endpoint").get<std::string>(), [&] {
                                             session_detail::require_orphan(read() == expected);
                                         });
        });
    });
}
} // namespace voyemu::api

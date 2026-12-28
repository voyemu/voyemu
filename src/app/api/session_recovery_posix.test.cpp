#include "api/platform_file.hpp"
#include "api/session_recovery.hpp"
#include "error.hpp"
#include "model.hpp"
#include "os/orphan_scope_posix.hpp"
#include "os/process.hpp"
#include "profiles/profile_runtime.hpp"
#include "session.hpp"
#include "session_internal.hpp"
#include <filesystem>
#include <iostream>
#include <string>

namespace {
using namespace voyemu;
using namespace voyemu::api;

void check(bool value, const char *message) {
    if (!value) {
        std::cerr << "session recovery POSIX test failed: " << message << "\n";
        std::exit(1);
    }
}
} // namespace

int main() try {
    const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                      ("session-recovery-api-" + random_token());

    ensure_private_directory(root);
    const std::string profile = "recoveryscope";
    const auto identity = machine_identity(profile, std::string{});
    const auto scoped = native_machine_directory(root, profile, identity);
    const auto active_directory = native_current_active_directory(root, profile, identity);
    const auto id = random_token();
    const auto ownership = random_token();
    const auto directory = native_session_directory(root, profile, identity, id);
    const auto endpoint = session_detail::session_control_endpoint(directory, id).string();

    ensure_private_directory(scoped / "active");
    ensure_private_directory(directory);
    const Json record{{"schema", 1},
                      {"profile", profile},
                      {"session_id", id},
                      {"directory", directory.string()},
                      {"endpoint", endpoint}};
    write_private_json(scoped / "active" / (profile + ".json"), record);
    const auto write_owner = [&] {
        write_private_json(directory / "session-owner.json",
                           {{"schema", 1},
                            {"session_id", id},
                            {"directory", directory.string()},
                            {"origin", "voyemu-native-supervisor"},
                            {"creator_pid", 999999999}});
    };
    write_owner();
    write_private_json(
            directory / "automation-owner.json",
            {{"schema", 1}, {"profile", profile}, {"session_id", id}, {"ownership_id", ownership}});
    write_private_json(directory / "runtime.json", {{"schema", 1},
                                                    {"session_id", id},
                                                    {"endpoint", endpoint},
                                                    {"deliveries", Json::object()},
                                                    {"stopped", false}});
    write_private_json(directory / "host-processes.json",
                       {{"schema", 1}, {"session_id", id}, {"processes", Json::array()}});

    const auto read = [&] {
        return session_detail::read_orphan_scope(root, profile, identity, record, ownership,
                                                 std::nullopt);
    };

    {
        // A capture from before the exclusive zone of the recovery goes stale when a teardown
        // writer changes a receipt outside it: only the zone-local capture of the fixed order
        // compares equal, the pre-fix outside capture is refused.
        const auto stale = read();
        write_private_json(directory / "host-processes.json",
                           {{"schema", 1},
                            {"session_id", id},
                            {"processes", Json::array({Json{{"pid", 999999998}}})}});
        const auto expected = read();
        session_detail::with_orphan_scope(expected, read, [] {
            return true;
        });
        std::string refusal;
        try {
            session_detail::with_orphan_scope(stale, read, [] {
                return false;
            });
        } catch (const VoyemuError &error) {
            refusal = error.what();
        }

        check(refusal.starts_with("SESSION_STOP_IDENTITY_UNKNOWN:"),
              "a pre-zone capture survived a scope change outside the exclusive zone");
    }

    {
        // Both leases of the exclusive zone frame the readings: a capture that happens before
        // them misses a scope change made outside it, exactly as the unfixed path read.
        const FileLock launch(active_directory / (profile + ".launch.lock"));
        const FileLock supervisor(active_directory / (profile + ".supervisor.lock"));
        const auto expected = read();
        session_detail::with_orphan_scope(expected, read, [] {
            return true;
        });
    }

    {
        // An owner change inside the exclusive zone is still refused: no reading, captured before
        // or after the fix, accepts a session owned by another caller.
        write_private_json(directory / "automation-owner.json",
                           {{"schema", 1},
                            {"profile", profile},
                            {"session_id", id},
                            {"ownership_id", std::string(32, '0')}});
        std::string owner_refusal;
        try {
            (void)read();
        } catch (const VoyemuError &error) {
            owner_refusal = error.what();
        }

        check(owner_refusal.starts_with("SESSION_STOP_IDENTITY_UNKNOWN:"),
              "an explicit recovery accepted a session owned by another caller");
    }

    {
        // The whole recovery path of a stopped supervisor returns the terminal record.
        write_private_json(directory / "automation-owner.json", {{"schema", 1},
                                                                 {"profile", profile},
                                                                 {"session_id", id},
                                                                 {"ownership_id", ownership}});
        const auto terminal = recover_stopped_supervisor(root, profile, identity, record, ownership,
                                                         active_directory, false);

        if (!terminal.has_value()) {
            check(false, "stopped supervisor recovery returned no terminal record");
        } else {
            check(terminal->at("stopped") == true && terminal->at("session_id") == id,
                  "stopped supervisor recovery published no terminal record of the session");
        }
    }

    std::filesystem::remove_all(root);
    std::cout << "session recovery POSIX PASS\n";

    return 0;
} catch (const std::exception &failure) {
    std::cerr << "session recovery POSIX test failed: " << failure.what() << "\n";

    return 1;
}

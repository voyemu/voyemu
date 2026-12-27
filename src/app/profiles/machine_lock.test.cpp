#include "machine_lock.hpp"
#include "os/fs.hpp"
#include "os/process.hpp"
#include <iostream>

namespace {
using namespace voyemu;
namespace fs = std::filesystem;

void check(bool ok) {
    if (!ok) {
        throw std::runtime_error("unexpected machine admission");
    }
}

void refused(const std::function<void()> &attempt) {
    try {
        attempt();
    } catch (const VoyemuError &) {
        return;
    }

    throw std::runtime_error("conflicting machine owner accepted");
}
} // namespace

int main() try {
    const auto base = fs::canonical(fs::temp_directory_path()) / ("machine-lock-" + random_token());

    check(fs::create_directory(base));
    const auto first = base / "one", second = base / "two";
    const auto machine = machine_identity("fixture", {});
    const auto seed = first / "machines" / machine.name;
    const auto id = random_token();
    const auto session = native_session_directory(first, machine.profile, machine, id);
    const auto other = native_session_directory(
            second, machine.profile, machine_identity(machine.profile, machine.name), id);
    ensure_private_directory(seed);
    ensure_private_directory(session);
    ensure_private_directory(other);
    { const StoppedMachineLock status(seed, false); }
    check(fs::is_empty(seed));
    const auto stopped = [&] {
        const StoppedMachineLock lock(seed);
    };
    const auto status = [&] {
        const StoppedMachineLock lock(seed, false);
    };
    {
        const MachineLaunchLock start(seed);
        refused(stopped);
        refused(status);
        MachineSupervisorLock(seed).reserve(session);
        refused([&] {
            MachineSupervisorLock(seed).reserve(other);
        });
    }
    // The launcher exited after reservation, before the child could claim it.
    refused(stopped);
    refused(status);
    refused([&] {
        require_machine_epoch(seed, other);
    });
    require_machine_epoch(seed, session);
    const auto pid = os::current_process();
    authorize_machine_supervisor(seed, session, pid);
    const auto proof = read_private_json(session / "machine-handoff.json");
    auto reused = proof;
    reused["child"]["start"] = "different-process";
    write_private_json(session / "machine-handoff.json", reused);
    refused([&] {
        MachineSupervisorLock(seed).claim(session);
    });
    write_private_json(session / "machine-handoff.json", proof);
    {
        const MachineSupervisorLock supervisor(seed);
        supervisor.claim(session);
        refused(stopped);
        refused(status);
    }
    // Even after supervisor death the epoch stays busy. A repeated private invocation cannot
    // use the authorization again, nor may another root retire the epoch using the same id.
    refused(stopped);
    refused([&] {
        MachineSupervisorLock(seed).claim(session);
    });
    const Json terminal{{"schema", 1},
                        {"deliveries", Json::object()},
                        {"stopped", true},
                        {"session_id", id},
                        {"endpoint", "test"}};
    refused([&] {
        MachineSupervisorLock(seed).finish(other, "test", terminal);
    });
    refused([&] {
        MachineSupervisorLock(seed).finish(session, "wrong", terminal);
    });
    auto incomplete = terminal;
    incomplete["deliveries"]["qnx"]["cleanup"] = {
            {"status", "removed_after_handoff"}, {"processed", true}, {"ram_removed", false}};
    refused([&] {
        MachineSupervisorLock(seed).finish(session, "test", incomplete);
    });
    refused(stopped);
    const auto record = [&](const fs::path &root, const fs::path &directory) {
        const auto scoped = native_machine_directory(root, machine.profile, machine);
        const Json active{{"schema", 1},
                          {"profile", machine.profile},
                          {"directory", directory.string()},
                          {"session_id", id},
                          {"endpoint", "test"}};
        write_private_json(scoped / "active/fixture.json", active);
        write_private_json(scoped / "activation.json", {{"profile", machine.profile},
                                                        {"seed", seed.string()},
                                                        {"schema", 1},
                                                        {"kind", "runtime-configuration"},
                                                        {"manifest_sha256", std::string(64, 'a')}});

        return active;
    };
    const auto foreign = record(second, other);
    write_private_json(other / "machine-selection.json",
                       {{"seed", seed.string()},
                        {"machine", machine.name},
                        {"manifest_sha256", std::string(64, 'a')}});
    unsigned calls = 0;
    const auto recover = [&] {
        ++calls;

        return terminal;
    };
    refused([&] {
        recover_machine_epoch(second, machine, foreign, seed, recover);
    });
    check(!calls);
    const auto own = record(first, session);
    write_private_json(session / "session-owner.json", {{"schema", 1},
                                                        {"session_id", id},
                                                        {"origin", "voyemu-native-supervisor"},
                                                        {"directory", session.string()},
                                                        {"creator_pid", pid}});
    refused([&] {
        recover_machine_epoch(first, machine, own, seed, [] {
            return Json{{"stopped", false}};
        });
    });
    refused(stopped);
    check(recover_machine_epoch(first, machine, own, seed, recover) == terminal && calls == 1);
    stopped();
    status();
    {
        const MachineLaunchLock restart(seed);
        refused(stopped);
        refused([&] {
            const MachineLaunchLock competing(seed);
        });
    }
    // Lock files in a copied, stopped machine carry no ownership of the original installation.
    const auto copy = second / "machines" / machine.name;
    ensure_private_directory(copy);

    // The only contents are the two empty leases. Copy them with explicit user ownership:
    // a Windows copy with the token's default owner can belong to Administrators instead.
    for (const auto &entry : fs::directory_iterator(seed)) {
        check(entry.is_regular_file() && entry.file_size() == 0);
        const auto destination = copy / entry.path().filename();
        check(os::create_private_file(destination) && os::private_to_user(destination, false));
        check(!fs::equivalent(entry.path(), destination));
    }

    check(fs::exists(copy / ".voyemu-launch.lock") && fs::exists(copy / ".voyemu-supervisor.lock"));
    {
        const StoppedMachineLock local(seed), independent(copy, false);
        refused(stopped);
        refused([&] {
            const StoppedMachineLock competing(copy);
        });
    }
    check(fs::canonical(base) == base);
    fs::remove_all(base);
    std::cout << "machine lock PASS\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

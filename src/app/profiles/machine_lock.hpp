#pragma once
#include "profile_runtime.hpp"
#include <functional>
#include <optional>

namespace voyemu {
// The same first byte is exclusive on native hosts and through Wine. Never unlink a lock file.
class MachineFileLock {
public:
    explicit MachineFileLock(const std::filesystem::path &path, bool create = true);
    ~MachineFileLock();
    MachineFileLock(const MachineFileLock &) = delete;
    MachineFileLock &operator=(const MachineFileLock &) = delete;

private:
    std::intptr_t handle_ = -1;
};

// Both names live in the machine, not in the installation that happens to run it. A start holds
// launch through readiness; its supervisor takes over the second lease before opening any disk.
class MachineLaunchLock {
public:
    explicit MachineLaunchLock(const std::filesystem::path &seed, bool create = true);

private:
    std::optional<MachineFileLock> launch_;
};

class MachineSupervisorLock {
public:
    explicit MachineSupervisorLock(const std::filesystem::path &seed, bool create = true);
    void require_idle() const;
    void reserve(const std::filesystem::path &directory) const;
    void claim(const std::filesystem::path &directory) const;
    void finish(const std::filesystem::path &directory, const std::string &endpoint,
                const Json &terminal) const;

private:
    std::filesystem::path seed_;
    std::optional<MachineFileLock> supervisor_;
};

class StoppedMachineLock {
public:
    explicit StoppedMachineLock(const std::filesystem::path &seed, bool create = true)
        : launch_(seed, create), supervisor_(seed, create) {
        supervisor_.require_idle();
    }

private:
    MachineLaunchLock launch_;
    MachineSupervisorLock supervisor_;
};

// Only the child started for this reservation may consume it. An interrupted handoff, like an
// interrupted guest, leaves the machine fenced. A free kernel lock is not evidence of shutdown.
void authorize_machine_supervisor(const std::filesystem::path &seed,
                                  const std::filesystem::path &directory, std::int64_t pid,
                                  const std::string &launch_storage = {});
void require_machine_epoch(const std::filesystem::path &seed,
                           const std::filesystem::path &directory);
bool machine_epoch_pending(const std::filesystem::path &seed);
// Explicit stop only. The caller holds both installation-local locks.
Json recover_machine_epoch(const std::filesystem::path &root, const MachineIdentity &machine,
                           const Json &record, const std::filesystem::path &requested,
                           const std::function<Json()> &recover);
} // namespace voyemu

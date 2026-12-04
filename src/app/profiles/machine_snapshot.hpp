#pragma once
#include "profile_runtime.hpp"
#include <algorithm>

namespace voyemu {
enum class MachineGuest {
    android,
    qnx
};

inline bool valid_machine_snapshot_name(std::string_view name) {
    return valid_profile_name(name) && !name.ends_with('.') && name.size() <= 80 &&
           std::none_of(name.begin(), name.end(), [](char c) {
               return c >= 'A' && c <= 'Z';
           });
}

// The caller holds the machine's launch and supervisor locks and has verified it is stopped.
Json machine_snapshot(const std::filesystem::path &root, const MachineIdentity &machine,
                      const std::filesystem::path &seed, const std::string &name, bool restore,
                      const std::function<void()> &before_inspection = {},
                      const std::function<void()> &after_replacement = {},
                      const std::function<void()> &after_staging = {});
// A pending transaction fences readers and writers until explicit recovery.
void require_machine_restore_complete(const std::filesystem::path &seed);
bool machine_restore_cold(const std::filesystem::path &seed, MachineGuest guest);
void consume_machine_restore_cold(const std::filesystem::path &seed, MachineGuest guest);
} // namespace voyemu

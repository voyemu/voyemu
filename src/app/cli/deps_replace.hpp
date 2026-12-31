#pragma once
#include "model.hpp"
#include "os/fs.hpp"
#include <functional>

namespace voyemu {
class InstallationLocks;
}
namespace voyemu::sdk_replace {
using Cleanup = std::uintmax_t (*)(const std::filesystem::path &);
using Move = std::function<bool(const std::filesystem::path &, const std::filesystem::path &)>;
inline constexpr bool (*move_exclusive)(const std::filesystem::path &,
                                        const std::filesystem::path &) = os::rename_exclusive;
// The installer holds native-sdk.lock from inspection through publication or recovery.
Json identity(const std::filesystem::path &directory);
void publish(const std::filesystem::path &sdk, const std::filesystem::path &stage,
             const Json &expected, const Move &move = move_exclusive,
             Cleanup cleanup = std::filesystem::remove_all,
             const InstallationLocks *locks = nullptr);
} // namespace voyemu::sdk_replace

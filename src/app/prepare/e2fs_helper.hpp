#pragma once
#include "model.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include <filesystem>
#include <string>
namespace voyemu {
// Host key of the e2fsprogs.helpers pins in toolchain.json.
inline const char *e2fs_helper_host() {
    return os::host_windows               ? "win32-x64"
           : os::platform_name == "macOS" ? "darwin-arm64"
                                          : "linux-x64";
}

// Installs the image helper name of this host, pinned in helpers (e2fsprogs.helpers of
// toolchain.json), as a single executable and returns its path.
// install_pinned_asset provides the CI-built release asset; an installed helper is checked against
// its pin on every call.
inline std::filesystem::path install_e2fs_helper(const std::filesystem::path &root,
                                                 const Json &helpers, const std::string &name,
                                                 bool offline, std::uint64_t reserve,
                                                 const DownloadTransport &transport = {}) {
    const auto &pin = helpers.at(e2fs_helper_host()).at(name);
    const auto sha = pin.at("sha256").get<std::string>();

    return install_pinned_asset(root, {pin.at("url").get<std::string>(), sha, 32ULL << 20}, offline,
                                reserve, transport, ToolFile::e2fs);
}
} // namespace voyemu

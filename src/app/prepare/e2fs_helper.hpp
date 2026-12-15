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
// toolchain.json), into .local/toolchains/e2fs-helpers/<sha256> and returns its path.
// install_pinned_asset provides the CI-built release asset; an installed helper is checked against
// its pin on every call.
inline std::filesystem::path install_e2fs_helper(const std::filesystem::path &root,
                                                 const Json &helpers, const std::string &name,
                                                 bool offline, std::uint64_t reserve,
                                                 const DownloadTransport &transport = {}) {
    const auto &pin = helpers.at(e2fs_helper_host()).at(name);
    const auto sha = pin.at("sha256").get<std::string>();
    const auto folder = root / ".local/toolchains/e2fs-helpers" / sha;

    const auto helper = folder / (name + std::string(os::executable_suffix));
    const auto pinned = [&](const std::filesystem::path &file) {
        return std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) &&
               std::filesystem::hard_link_count(file) == 1 && sha256_file(file) == sha;
    };

    if (std::filesystem::exists(std::filesystem::symlink_status(helper))) {
        if (!pinned(helper)) {
            throw VoyemuError("E2FS_HELPER",
                              "installed helper differs from its pin: " + helper.string());
        }

        record_local_asset_use(root, sha);

        return helper;
    }

    ensure_private_directory(folder);
    const auto temporary = folder / (".part-" + random_token());
    DownloadPin download;
    download.url = pin.at("url").get<std::string>();
    download.sha256 = sha;
    download.maximum_bytes = 32ULL << 20;
    std::filesystem::copy_file(install_pinned_asset(root, download, offline, reserve, transport),
                               temporary);
    std::filesystem::permissions(temporary,
                                 std::filesystem::perms::owner_all |
                                         std::filesystem::perms::group_read |
                                         std::filesystem::perms::group_exec,
                                 std::filesystem::perm_options::replace);

    if (!pinned(temporary)) {
        std::filesystem::remove(temporary);

        throw VoyemuError("E2FS_HELPER", "copied helper differs from its pin");
    }

    std::filesystem::rename(temporary, helper);

    return helper;
}
} // namespace voyemu

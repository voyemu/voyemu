#include "java_runtime.hpp"
#include "e2fs_helper.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "progress.hpp"
#include "sdk_archive.hpp"
#include "toolchain_manifest.hpp"
namespace voyemu {
std::filesystem::path java_developer_jdk(const std::filesystem::path &root) {
    const auto host = std::string(os::build_tools_host);
    auto home = root / embedded_toolchain_manifest()
                               .at("developerTools")
                               .at(host)
                               .at("jdk")
                               .at("directory")
                               .get<std::string>();

    // The macOS archive wraps the JDK home in Contents/Home.
    if (os::platform_name == "macOS") {
        home /= "Contents/Home";
    }

    return home;
}

std::filesystem::path install_java_runtime(const std::filesystem::path &root, const Json &pins,
                                           bool offline, std::uint64_t reserve,
                                           const DownloadTransport &transport) {
    const std::string host = e2fs_helper_host(), asset = "java-runtime-" + host + ".zip";
    const auto &pin = pins.at("assets").at(host);
    const auto sha = pin.at("sha256").get<std::string>();
    const auto folder = pinned_asset_cache(root) / ("java-runtime-" + sha);
    const auto executable = std::filesystem::path("bin") /
                            ("java" + std::string(os::executable_suffix));
    const auto java = folder / executable;
    const auto require_java = [](const std::filesystem::path &file, bool installing) {
        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file))) {
            throw VoyemuError("JAVA_RUNTIME", "runtime lacks bin/java");
        }

        if (installing && !os::host_windows) {
            std::filesystem::permissions(file, std::filesystem::perms::owner_exec,
                                         std::filesystem::perm_options::add);
        }

        if (!os::has_execute_permission(file)) {
            throw VoyemuError("JAVA_RUNTIME", "bin/java is not executable");
        }
    };

    constexpr std::uint64_t maximum = 1ULL << 30;
    const DownloadPin download{pin.at("url").get<std::string>(),
                               sha,
                               256ULL << 20,
                               DownloadEncoding::raw,
                               asset,
                               "java_runtime",
                               pins.value("version", std::string{})};
    const auto names = download_names(download);
    const auto archive = install_pinned_asset(root, download, offline, reserve, transport);

    if (std::filesystem::exists(std::filesystem::symlink_status(folder))) {
        verify_sdk_archive(archive, sha, folder, maximum);

        require_java(java, false);

        return java;
    }

    const auto stage = tool_stage(root);
    const auto staging = stage / "runtime";

    try {
        progress::report("extract", names);
        extract_sdk_archive(archive, sha, staging, reserve, maximum, true);

        require_java(staging / executable, true);

        if (!os::rename_exclusive(staging, folder)) {
            verify_sdk_archive(archive, sha, folder, maximum);
            require_java(java, false);
            std::filesystem::remove_all(staging);
        }

        std::filesystem::remove(stage);
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove_all(stage, ignored);
        throw;
    }

    return java;
}
} // namespace voyemu

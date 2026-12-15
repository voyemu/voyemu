#include "java_runtime.hpp"
#include "e2fs_helper.hpp"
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
    const auto cache = root / ".local/toolchains/java-runtime", folder = cache / sha;
    const auto java = folder / "bin" / (std::string("java") + std::string(os::executable_suffix));

    if (std::filesystem::exists(std::filesystem::symlink_status(folder))) {
        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(java))) {
            throw VoyemuError("JAVA_RUNTIME",
                              "installed runtime lacks bin/java: " + folder.string());
        }

        record_local_asset_use(root, sha);

        return java;
    }

    ensure_private_directory(cache);
    const DownloadPin download{pin.at("url").get<std::string>(),
                               sha,
                               256ULL << 20,
                               DownloadEncoding::raw,
                               asset,
                               "java_runtime",
                               pins.value("version", std::string{})};
    const auto names = download_names(download);
    const auto archive = install_pinned_asset(root, download, offline, reserve, transport);
    const auto staging = cache / (".part-" + random_token());

    try {
        progress::report("extract", names);
        extract_sdk_archive(archive, sha, staging, reserve, 1ULL << 30, true);

        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(
                    staging / "bin" /
                    (std::string("java") + std::string(os::executable_suffix))))) {
            throw VoyemuError("JAVA_RUNTIME", "runtime archive lacks bin/java");
        }

        std::filesystem::rename(staging, folder);
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove_all(staging, ignored);
        throw;
    }

    return java;
}
} // namespace voyemu

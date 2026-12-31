#pragma once
#include "download.hpp"
#include "model.hpp"
#include <filesystem>
namespace voyemu {
// Installs android-java.zip, the CI-built guest Java and component resources of
// the profiles pinned in pin (androidJava of toolchain.json), into
// .local/toolchains/android-java-<sha256>.zip and returns it. The asset
// installer install_android_asset gets the archive: an unpublished asset stops
// with ASSET_MISSING and offline without a cached asset with DOWNLOAD_OFFLINE.
std::filesystem::path install_android_java(const std::filesystem::path &root, const Json &pin,
                                           bool offline, std::uint64_t reserve,
                                           const DownloadTransport &transport = {});
} // namespace voyemu

#pragma once
#include "download.hpp"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace voyemu {
// The checksum list of the locally built assets of a source checkout, relative to its root, which
// `java src/dev/ci/AssetPins.java . local KIND...` writes in the format of sha256sum; each line
// names a file by its SHA-256 and its path relative to the root.
inline constexpr std::string_view local_asset_list = ".local/build/assets/SHA256SUMS";
// The shared cache of the release assets of root, one <sha256>.blob per asset.
std::filesystem::path pinned_asset_cache(const std::filesystem::path &root);
// Installs the release asset that pin names, a {url, sha256} pin of toolchain.json built in CI and
// published as a release asset, into the asset cache of root and returns the verified file. The
// cache is keyed by the SHA-256 of the asset. Without a cached file it takes the file with that
// SHA-256 from the local asset list of a source checkout, or else downloads the asset. Every caller
// gets the same behavior: a cached or local file is used offline, offline without one stops with
// DOWNLOAD_OFFLINE, an unpublished asset (HTTP 404) stops with ASSET_MISSING, and a network failure
// or a file that differs from its pin stops with its own error. Nothing is built.
std::filesystem::path install_pinned_asset(const std::filesystem::path &root,
                                           const DownloadPin &pin, bool offline,
                                           std::uint64_t reserve,
                                           const DownloadTransport &transport = {});
// The SHA-256 of each asset that the local asset list of the source checkout root names and the
// toolchain manifest of the launcher pins, sorted. A machine prepared while the list names one is
// not portable: its assets are not published yet.
std::vector<std::string> unpublished_asset_pins(const std::filesystem::path &root);
} // namespace voyemu

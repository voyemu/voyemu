#pragma once
#include "download.hpp"
#include "model.hpp"
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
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
// Records the pinned assets actually selected by one preparation step on this thread. A warm
// cache hit is also use of that pin; index membership alone is not. Receipts carry this snapshot
// when the output of the step is published or reused later.
class LocalAssetUse {
public:
    explicit LocalAssetUse(const std::filesystem::path &root);
    ~LocalAssetUse();
    LocalAssetUse(const LocalAssetUse &) = delete;
    LocalAssetUse &operator=(const LocalAssetUse &) = delete;

    void retain(const Json &receipt);
    void save(Json &receipt) const;
    // Check all retained and newly used pins before publishing any part of an upgrade.
    void refuse_unpublished_upgrade(std::string_view operation) const;

private:
    friend void record_local_asset_use(const std::filesystem::path &, std::string_view);
    std::filesystem::path root_;
    std::set<std::string> used_;
    LocalAssetUse *previous_;
};

void record_local_asset_use(const std::filesystem::path &root, std::string_view sha);
// Unset, empty and "0" leave in-place upgrades permissive.
bool upgrade_refuses_unpublished_assets();
} // namespace voyemu

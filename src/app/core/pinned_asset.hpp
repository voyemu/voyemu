#pragma once
#include "download.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/state_file.hpp"
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
namespace voyemu {
// The checksum list of the locally built assets of a source checkout, relative to its root, which
// `java src/dev/ci/AssetPins.java . local KIND...` writes in the format of sha256sum; each line
// names a file by its SHA-256 and its path relative to the root.
inline constexpr std::string_view local_asset_list = ".local/work/assets/SHA256SUMS";
// An archive stays available offline. Raw assets are their own installation.
enum class ToolFile {
    archive,
    component_source,
    source,
    module,
    e2fs,
    jar,
    platform,
    observer,
    license
};
std::filesystem::path tool_file(const std::filesystem::path &root, const std::string &sha,
                                ToolFile role = ToolFile::archive);
DownloadedBlob download_tool(const DownloadPin &pin, const std::filesystem::path &root,
                             bool offline, std::uint64_t reserve,
                             const DownloadTransport &transport = {},
                             ToolFile role = ToolFile::archive, std::uint64_t exact_bytes = 0);
// Only for managed tools, not user-supplied inputs or private worker mounts.
enum class ToolMode {
    shared_data,
    private_data,
    host_binary,
    sdk_library,
    engine,
    writer_lock
};
os::StateStamp checked_tool_stamp(const std::filesystem::path &file, ToolMode mode);
void check_tool_address(const std::filesystem::path &root, const std::string &sha,
                        const std::filesystem::path &file);

// A shared writer must still own the empty, single-name lock when it publishes.
class ToolLock {
public:
    enum class Kind {
        download,
        sdk,
        engine,
        factory
    };
    ToolLock(const std::filesystem::path &path, Kind kind,
             std::optional<os::StateStamp> expected = {});
    void verify() const;

private:
    std::filesystem::path path_;
    std::unique_ptr<os::FileLock> lock_;
    os::StateStamp stamp_;
    ToolMode mode_;
};

// The combined deps operation holds distinct factory, SDK and engine locks across
// all three publications. Nested installers borrow that set instead of relocking.
class InstallationLocks {
public:
    enum class Scope {
        sdk,
        engine,
        factory,
        installed,
        deps
    };
    InstallationLocks(const std::filesystem::path &root, Scope scope,
                      const InstallationLocks *held = nullptr);
    void before_publish() const;
    void verify() const;

private:
    std::filesystem::path store_;
    const InstallationLocks *held_;
    bool bindings_;
    mutable std::optional<os::StateStamp> writer_;
    mutable std::unique_ptr<ToolLock> factory_, engine_;
    std::unique_ptr<ToolLock> sdk_;
};

// Library, SDK and platform pins all address a single non-executable JAR.
void check_tool_jar(const std::filesystem::path &file);
// Fresh private staging on the same volume, outside the store.
std::filesystem::path tool_stage(const std::filesystem::path &root);
// Publish a verified derived file (or an immutable receipt) without replacing a winner.
void publish_tool_bytes(const std::filesystem::path &root, const std::filesystem::path &file,
                        std::string_view bytes, const std::string &sha,
                        const InstallationLocks *locks = nullptr);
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
                                           const DownloadTransport &transport = {},
                                           ToolFile role = ToolFile::archive);
// An empty output selects guest Java; a native output names the handoff, never
// the flat file.
std::filesystem::path android_asset_path(const std::filesystem::path &root, const std::string &sha,
                                         std::string_view output = {});
// Returns an empty path on a miss. An invalid file or workspace is an error, never a miss or a
// write: an explicit VOYEMU_WORK_DIR must exist and be trusted, an existing tmp must be trusted,
// and the staging tree must stay outside the asset store as an object, whatever its spelling.
std::filesystem::path selected_android_asset(const std::filesystem::path &root,
                                             const std::string &sha, std::string_view output = {});
std::filesystem::path
install_android_asset(const std::filesystem::path &root, const DownloadPin &pin, bool offline,
                      std::uint64_t reserve, const DownloadTransport &transport,
                      std::string_view output = {},
                      const std::function<void(const std::filesystem::path &)> &inspect = {});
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

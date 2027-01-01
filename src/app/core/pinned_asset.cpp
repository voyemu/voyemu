#include "pinned_asset.hpp"
#include "check.hpp"
#include "logging.hpp"
#include "model.hpp"
#include "ordinary_path.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "os/state_file.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "project_files.hpp"
#include "quickboot.hpp"
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <thread>
namespace voyemu {
namespace {
std::filesystem::path utf8_path(std::string_view text) {
    return std::u8string(text.begin(), text.end());
}

// The SHA-256 and file of each line of the local asset list of the source checkout root.
std::vector<std::pair<std::string, std::filesystem::path>>
local_assets(const std::filesystem::path &root) {
    std::vector<std::pair<std::string, std::filesystem::path>> assets;
    const auto list = root / utf8_path(local_asset_list);

    if (!project_source_checkout(root) || !std::filesystem::exists(list)) {
        return assets;
    }

    std::ifstream in(list, std::ios::binary);

    if (!in) {
        throw VoyemuError("ASSET_LOCAL", "local asset list cannot be read: " + list.string());
    }

    // Lines of sha256sum: the SHA-256, a space, a space or the binary marker *, the file.
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        if (line.empty()) {
            continue;
        }

        if (line.size() < 67 || !sha256_text(line.substr(0, 64)) || line[64] != ' ' ||
            (line[65] != ' ' && line[65] != '*')) {
            throw VoyemuError("ASSET_LOCAL",
                              "local asset list line is not in the format of sha256sum: " +
                                      list.string());
        }

        assets.emplace_back(line.substr(0, 64),
                            root / utf8_path(std::string_view(line).substr(66)));
    }

    return assets;
}

// The local file that the local asset list of root names for sha256, if any.
std::optional<std::filesystem::path> local_asset(const std::filesystem::path &root,
                                                 std::string_view sha256) {
    for (const auto &[sha, file] : local_assets(root)) {
        if (sha == sha256) {
            return file;
        }
    }

    return std::nullopt;
}

thread_local LocalAssetUse *current_use = nullptr;
} // namespace

std::filesystem::path pinned_asset_cache(const std::filesystem::path &root) {
    return root / ".local/toolchains";
}

std::filesystem::path tool_file(const std::filesystem::path &root, const std::string &sha,
                                ToolFile role) {
    const Check need{"DOWNLOAD_PIN"};

    need(sha256_text(sha), "full lowercase tool SHA-256 required");
    const auto tools = pinned_asset_cache(root);

    switch (role) {
    case ToolFile::archive:
        return tools / ("archive-" + sha + ".blob");
    case ToolFile::component_source:
        return tools / "downloads/sources" / sha;
    case ToolFile::source:
        return tools / ("source-" + sha);
    case ToolFile::module:
        return tools / ("qnx-module-" + sha + ".bin");
    case ToolFile::e2fs:
        return tools / ("e2fs-" + sha + std::string(os::executable_suffix));
    case ToolFile::jar:
    case ToolFile::platform:
        return tools / ("jar-" + sha + ".jar");
    case ToolFile::observer:
        return tools / ("observer-" + sha + ".dex");
    case ToolFile::license:
        return tools / ("license-" + sha + ".txt");
    }

    throw VoyemuError("DOWNLOAD_PIN", "unknown tool role");
}

namespace {
void asset_path(const std::filesystem::path &path) {
    ordinary_path(path, Check{"DOWNLOAD_PATH"}, PathForm::CanonicalAncestors,
                  "absolute normalized asset path required", "linked asset path",
                  PathLinks::Reparse);
}

std::optional<os::StateStamp> check_writer_lock(const std::filesystem::path &tools) {
    const auto path = tools / "download.lock";

    if (!std::filesystem::exists(std::filesystem::symlink_status(path))) {
        return {};
    }

    const Check need{"DOWNLOAD_CACHE"};
    const auto stamp = checked_tool_stamp(path, ToolMode::writer_lock);
    need(stamp.bytes == 0, "empty download lock required");

    return stamp;
}

// Java producers use the same range, not the C++ directory lock. Acquire in
// this order only. Immutable, already verified reads need no extra lock file.
std::unique_ptr<ToolLock> writer_lock(const std::filesystem::path &tools,
                                      const std::filesystem::path &file) {
    const auto name = file.filename().string();

    if (!(name.starts_with("archive-") || name.starts_with("jar-") ||
          name.starts_with("source-")) ||
        std::filesystem::exists(std::filesystem::symlink_status(file))) {
        return {};
    }

    return std::make_unique<ToolLock>(tools / "download.lock", ToolLock::Kind::download);
}

// A CTest workspace can be readable by others. Only the new leaf belongs to this transfer.
struct AssetStage {
    std::filesystem::path path;
    std::optional<os::FileObject> identity;

    ~AssetStage() {
        try {
            if (identity && os::owned_file_object(path, true).object == identity) {
                std::filesystem::remove(path); // Never recurse into abandoned or foreign entries.
            }
        } catch (...) {
            // Ignored: retain a non-empty or unverifiable directory.
        }
    }
};

void check_android_file(const std::filesystem::path &file, const std::string &sha, bool java) {
    const Check need{java ? "ANDROID_JAVA" : "COMPONENT_PIN"};

    asset_path(file);
    need(os::owned_file_object(file, false).object.has_value() &&
                 std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) &&
                 std::filesystem::hard_link_count(file) == 1 &&
                 std::filesystem::file_size(file) <= ((java ? 256ULL : 64ULL) << 20),
         "ordinary bounded Android asset required");
    using P = std::filesystem::perms;
    need(os::host_windows ||
                 std::filesystem::status(file).permissions() == (P::owner_read | P::owner_write),
         "private non-executable Android asset required");
    const auto epoch = cache_file_identity(file);
    need(sha256_file(file) == sha && cache_file_identity(file) == epoch,
         "Android asset differs from its pin: " + file.string());
}

// The workspace an asset stages through: VOYEMU_WORK_DIR when set, otherwise the task
// workspace of the root. Everything here is checked before the first write and before a cached
// asset is returned: an explicit workspace exists and is trusted, an implicit one may be absent,
// an existing tmp is a trusted directory, and the staging tree stays outside the asset store in
// fact, because an alias of either path names the same object. A shared ancestor of both, such as
// the root itself, stays allowed; only the store itself is refused.
struct AssetWorkspace {
    std::filesystem::path work, tmp;
    bool explicit_work = false;
};

AssetWorkspace asset_workspace(const std::filesystem::path &root,
                               const std::filesystem::path &tools) {
    const Check need{"DOWNLOAD_CACHE"};
    AssetWorkspace result;
    const auto *workspace = std::getenv("VOYEMU_WORK_DIR");

    result.explicit_work = workspace && *workspace;
    result.work = result.explicit_work ? utf8_path(workspace) : root / ".local/work";
    result.tmp = result.work / "tmp";
    asset_path(tools);
    asset_path(result.tmp);
    need(!os::volume_root(root) && !os::volume_root(result.work) &&
                 ((!result.explicit_work && !std::filesystem::exists(result.work)) ||
                  os::trusted_directory(result.work)),
         "trusted asset workspace required");

    if (std::filesystem::exists(std::filesystem::symlink_status(result.tmp))) {
        need(os::trusted_directory(result.tmp), "trusted temporary directory required");
    }

    const auto store = os::owned_file_object(tools, true).object;

    for (const auto &at : os::ancestors(result.tmp)) {
        const auto object = os::owned_file_object(at, true).object;

        if (store && object == store) {
            need(false, "cannot stage inside toolchains");
        }
    }

    return result;
}
} // namespace

std::filesystem::path android_asset_path(const std::filesystem::path &root, const std::string &sha,
                                         std::string_view output) {
    const Check need{"DOWNLOAD_PIN"};

    need(sha256_text(sha), "full lowercase Android asset SHA-256 required");
    need(output.empty() || (output != "." && output != ".." &&
                            output.find_first_of("/\\:") == std::string_view::npos),
         "ordinary native output name required");

    return root / ".local/toolchains" /
           (output.empty() ? "android-java-" + sha + ".zip" : "android-native-" + sha + ".elf");
}

std::filesystem::path selected_android_asset(const std::filesystem::path &root,
                                             const std::string &sha, std::string_view output) {
    const auto file = android_asset_path(root, sha, output);

    asset_path(file);
    (void)asset_workspace(root, file.parent_path());

    if (!std::filesystem::exists(std::filesystem::symlink_status(file))) {
        return {};
    }

    check_android_file(file, sha, output.empty());

    return file;
}

std::filesystem::path tool_stage(const std::filesystem::path &root) {
    const auto tools = pinned_asset_cache(root);
    const auto workspace = asset_workspace(root, tools);
    const auto &work = workspace.work;
    const auto &tmp = workspace.tmp;
    const bool explicit_work = workspace.explicit_work;
    const Check need{"DOWNLOAD_CACHE"};
    const auto directory = os::owned_file_object(tools, true).object;

    need(directory.has_value() && os::trusted_directory(tools), "trusted tool directory required");
    const auto path = tmp / ("asset-" + random_token());

    asset_path(work);
    need((explicit_work || os::create_private_directory(work)) && os::trusted_directory(work),
         "trusted asset workspace required");
    asset_path(tmp);

    // Compare existing objects, not spellings (including case aliases). The fixtures and the
    // store may themselves be below tmp, but the exclusively created leaf cannot contain them.
    for (const auto &at : os::ancestors(tmp)) {
        need(os::owned_file_object(at, true).object != directory, "cannot stage inside toolchains");
    }

    need(os::create_private_directory(tmp) && os::trusted_directory(tmp),
         "trusted temporary directory required");
    const auto parent = os::owned_file_object(tmp, true).object;
    need(parent && parent != directory && parent->volume == directory.value().volume &&
                 os::create_private_directory_exclusive(path),
         "exclusive staging on the toolchains volume required");
    need(os::private_to_user(path, true), "private asset staging required");

    return path;
}

os::StateStamp checked_tool_stamp(const std::filesystem::path &file, ToolMode mode) {
    const Check need{"DOWNLOAD_CACHE"};

    asset_path(file);
    const auto stamp = os::state_stamp(file);
    need(stamp.has_value(), "ordinary owned tool with one name required: " + file.string());

    if (!os::host_windows) {
        const auto bits = stamp.value().attributes & 07777U;
        // The SDK extractor retains the archive execute flag and the host umask.
        // Unlike data, a library or launcher can have execute bits, never set-id or shared writes.
        bool valid = false;

        switch (mode) {
        case ToolMode::engine:
            valid = bits == 0750;
            break;
        case ToolMode::sdk_library:
            // Ordinary extraction (022, 027 or 077), with or without the SDK's +0111.
            valid = bits == 0600 || bits == 0640 || bits == 0644 || bits == 0711 || bits == 0751 ||
                    bits == 0755;
            break;
        case ToolMode::host_binary:
            valid = (bits & 0400U) && !(bits & 07022U);
            break;
        case ToolMode::private_data:
            valid = bits == 0600;
            break;
        case ToolMode::shared_data:
            valid = bits == 0600 || bits == 0644;
            break;
        case ToolMode::writer_lock:
            // FileChannel.CREATE obeys umask. Never accept a shared writer outside the owner.
            valid = bits == 0600 || bits == 0640 || bits == 0644;
            break;
        }

        need(valid, "unsafe tool mode: " + file.string());
    }

    return stamp.value();
}

ToolLock::ToolLock(const std::filesystem::path &path, Kind kind,
                   std::optional<os::StateStamp> expected)
    : path_(path), mode_(kind == Kind::download ? ToolMode::writer_lock : ToolMode::private_data) {
    const Check need{kind == Kind::download ? "DOWNLOAD_CACHE"
                     : kind == Kind::sdk    ? "DEPS_LOCK"
                                            : "QNX_HOST"};
    const auto protocol = kind == Kind::download ? os::FileLock::Protocol::byte_range
                                                 : os::FileLock::Protocol::native;
    const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(5);

    asset_path(path);
    need(os::trusted_directory(path.parent_path()), "trusted lock directory required");

    // A retry must not follow a replacement to a second, uncontended range.
    for (bool first = true;; first = false) {
        std::optional<os::StateStamp> before;

        if (!first || std::filesystem::exists(std::filesystem::symlink_status(path))) {
            before = checked_tool_stamp(path, mode_);
            need(before->bytes == 0, "empty tool lock required");
            need(first || *before == stamp_, "tool lock changed while waiting");
        }

        need(!first || !expected || before == expected, "tool lock changed before open");
        lock_ = std::make_unique<os::FileLock>(path, true, protocol);
        stamp_ = checked_tool_stamp(path, mode_);

        // macOS can add com.apple.provenance at first writable open. Pin ctime from
        // that point, retaining the inode, birth time, mode, size and mtime across open.
        if (first && before && os::platform_name == "macOS") {
            before->changed = stamp_.changed;
        }

        need(!before || *before == stamp_, "tool lock changed on open");

        if (lock_->held()) {
            verify();

            return;
        }

        need(kind != Kind::factory, "factory binding already in preparation");
        need(kind != Kind::sdk, "installation already owned by another process");
        need(kind != Kind::engine, "engine already in preparation");
        need(std::chrono::steady_clock::now() < until, "tool writer lock unavailable");
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
}

void ToolLock::verify() const {
    const Check need{"DOWNLOAD_CACHE"};

    need(stamp_.bytes == 0 && lock_->holds({stamp_.volume, stamp_.index}) &&
                 checked_tool_stamp(path_, mode_) == stamp_,
         "tool lock changed");
}

InstallationLocks::InstallationLocks(const std::filesystem::path &root, Scope scope,
                                     const InstallationLocks *held)
    : store_(pinned_asset_cache(root)), held_(held),
      bindings_(scope == Scope::factory || scope == Scope::installed || scope == Scope::deps) {
    const Check need{scope == Scope::sdk ? "DEPS_LOCK" : "QNX_HOST"};

    if (held_) {
        need(held_->store_ == store_ && !held_->held_ &&
                     ((scope == Scope::sdk && held_->sdk_) ||
                      (scope == Scope::engine && held_->bindings_) ||
                      (scope == Scope::installed && held_->bindings_ && held_->sdk_ &&
                       held_->engine_)),
             "wrong installation lock set");
        verify();

        // An explicit binding does not need an engine installation or a new lock.
        if (scope == Scope::engine && !held_->engine_) {
            held_->engine_ = std::make_unique<ToolLock>(store_ / "qnx-host.lock",
                                                        ToolLock::Kind::engine);
            verify();
        }

        return;
    }

    // Inspect every participating name before creating any lock or recovering the SDK.
    // Take existing locks first (all native attempts are nonblocking); only a content
    // writer may wait, after the native locks and the store directory lock.
    need(root.is_absolute() && std::filesystem::canonical(root) == root,
         "canonical project root required");
    asset_path(store_);
    writer_ = check_writer_lock(store_);
    using Kind = ToolLock::Kind;
    struct Slot {
        std::filesystem::path path;
        Kind kind;
        std::unique_ptr<ToolLock> &guard;
        bool create;
        std::optional<os::StateStamp> stamp = {};
    };

    Slot slots[] = {{store_ / "installed.json.factory.lock", Kind::factory, factory_, false},
                    {store_ / "native-sdk.lock", Kind::sdk, sdk_,
                     scope == Scope::sdk || scope == Scope::deps},
                    {store_ / "qnx-host.lock", Kind::engine, engine_,
                     scope == Scope::engine || scope == Scope::deps}};

    for (auto &slot : slots) {
        if ((bindings_ || slot.create) &&
            std::filesystem::exists(std::filesystem::symlink_status(slot.path))) {
            slot.stamp = checked_tool_stamp(slot.path, ToolMode::private_data);
            need(slot.stamp->bytes == 0, "empty installation lock required");
        }
    }

    if (scope != Scope::installed && !std::filesystem::exists(store_)) {
        ensure_private_directory(store_);
    }

    for (bool existing : {true, false}) {
        for (auto &slot : slots) {
            if (slot.stamp.has_value() == existing && (existing || slot.create)) {
                slot.guard = std::make_unique<ToolLock>(slot.path, slot.kind, slot.stamp);
            }
        }
    }

    verify();
}

// A warm, invalid installation must not gain a missing factory lock merely by
// being checked. The SDK and engine guards are already held by deps; never wait
// on a factory owner who may be preparing the same engine.
void InstallationLocks::before_publish() const {
    if (held_) {
        held_->before_publish();

        return;
    }

    verify();

    if (bindings_ && !factory_) {
        factory_ = std::make_unique<ToolLock>(store_ / "installed.json.factory.lock",
                                              ToolLock::Kind::factory);
        verify();
    }
}

void InstallationLocks::verify() const {
    if (held_) {
        held_->verify();

        return;
    }

    for (const auto *lock : {factory_.get(), sdk_.get(), engine_.get()}) {
        if (lock) {
            lock->verify();
        }
    }

    if (bindings_) {
        const Check need{"QNX_HOST"};
        const auto unchanged = [&](const auto &guard, const char *name) {
            need(guard || !std::filesystem::exists(std::filesystem::symlink_status(store_ / name)),
                 "installation lock appeared");
        };
        unchanged(factory_, "installed.json.factory.lock");
        unchanged(sdk_, "native-sdk.lock");
        unchanged(engine_, "qnx-host.lock");
    }

    const auto current = check_writer_lock(store_);

    if (writer_) {
        const Check need{"DOWNLOAD_CACHE"};
        auto expected = *writer_;

        // A nested download can cause the first writable open on macOS.
        if (current && os::platform_name == "macOS") {
            expected.changed = current->changed;
        }

        need(current == expected, "download lock changed during installation");
    }

    writer_ = current;
}

namespace {
void check_payload(const std::filesystem::path &file, const std::filesystem::path &path) {
    const auto name = file.filename().string();

    if (file.extension() == ".jar") {
        check_tool_jar(path);
    } else if (file.extension() == ".blob" || name.starts_with("source-")) {
        (void)checked_tool_stamp(path, ToolMode::shared_data);
    } else if (name.starts_with("qnx-module-") || name.starts_with("license-") ||
               name.starts_with("qnx-guest-") || name.starts_with("portable-host-") ||
               name.starts_with("windows-factory-") || name == "installed.json") {
        (void)checked_tool_stamp(path, ToolMode::private_data);
    }
}
} // namespace

// Only address content files here, not receipts or previous bindings. A
// component source must be where the pinned helper reads it; a QNX header
// cannot be moved there just because it has the same bytes.
void check_tool_address(const std::filesystem::path &root, const std::string &sha,
                        const std::filesystem::path &file) {
    const Check need{"DOWNLOAD_CACHE"};
    const auto tools = pinned_asset_cache(root);

    check_writer_lock(tools);
    const auto other = [&](const auto &path) {
        if (file != path) {
            need(!std::filesystem::exists(std::filesystem::symlink_status(path)),
                 "conflicting tool address: " + path.string());
        }
    };

    for (const auto role :
         {ToolFile::archive, ToolFile::source, ToolFile::component_source, ToolFile::module,
          ToolFile::e2fs, ToolFile::jar, ToolFile::observer, ToolFile::license}) {
        const auto path = tool_file(root, sha, role);

        if (role == ToolFile::component_source) {
            asset_path(path.parent_path());
        }

        other(path);
    }

    other(tools / ("e2fs-" + sha + (os::host_windows ? "" : ".exe")));
    other(android_asset_path(root, sha));
    other(android_asset_path(root, sha, "native"));

    for (const auto *suffix : {".zip", ".tar.gz", ".tar.xz", ".tar.bz2", ".deb", ".ttf"}) {
        other(tools / ("archive-" + sha + suffix));
    }

    other(tools / ("direct-" + sha + ".sha256"));

    const auto claim = tools / (".publish-" + sha);
    asset_path(claim);

    const auto directory = os::filesystem_call_path(claim);

    if (std::filesystem::exists(std::filesystem::symlink_status(directory))) {
        const auto marker = claim / file.filename();
        std::error_code error;
        const std::filesystem::directory_iterator end;
        std::filesystem::directory_iterator entries(directory, error);
        const bool matching =
                !error && entries != end && entries->path() == directory / file.filename() &&
                entries.increment(error) == end && !error &&
                os::owned_file_object(marker, false).object.has_value() &&
                std::filesystem::hard_link_count(os::filesystem_call_path(marker), error) == 1 &&
                !error;
        // A matching publisher may have retired the claim during inspection.
        need(matching || !std::filesystem::exists(std::filesystem::symlink_status(directory)),
             "conflicting publication for " + sha);
    }
}

namespace {
// Bootstrap cannot safely open a public file with CMake file(LOCK). Elect
// one address, not one writer, by moving a nonempty directory. A concurrent
// or interrupted writer of that address can still finish the same object.
struct ToolClaim {
    std::filesystem::path path, marker, claim;
    std::optional<os::FileObject> identity;

    void acquire(const std::filesystem::path &root, const std::string &sha,
                 const std::filesystem::path &file, const std::filesystem::path &stage) {
        const Check need{"DOWNLOAD_CACHE"};
        check_tool_address(root, sha, file); // Another producer may have finished during transfer.
        path = pinned_asset_cache(root) / (".publish-" + sha);
        marker = path / file.filename();
        asset_path(path);
        claim = stage / "claim";
        need(os::create_private_directory_exclusive(claim), "private claim required");
        os::ExclusiveFile tag(claim / file.filename(), false,
                              os::ExclusiveFile::Owner::current_user);
        need(tag.open() && tag.close(), "cannot stage tool address");
        const auto own = os::owned_file_object(claim, true).object;
        need(own.has_value(), "owned claim required");

        if (os::rename_exclusive(claim, path)) {
            identity = own;
        } else {
            std::filesystem::remove(os::filesystem_call_path(claim / file.filename()));
            std::filesystem::remove(os::filesystem_call_path(claim));
            need(std::filesystem::exists(os::filesystem_call_path(path)) ||
                         std::filesystem::exists(file),
                 "cannot reserve publication for " + sha);
        }

        check_tool_address(root, sha, file);
    }

    ~ToolClaim() {
        try {
            if (identity && os::owned_file_object(path, true).object == identity &&
                os::rename_exclusive(path, claim)) {
                std::filesystem::remove(os::filesystem_call_path(claim / marker.filename()));
                std::filesystem::remove(os::filesystem_call_path(claim));
            }
        } catch (...) {
            // Ignored: a matching publisher can finish after interruption.
        }
    }
};
} // namespace

void check_tool_jar(const std::filesystem::path &file) {
    try {
        (void)checked_tool_stamp(file, ToolMode::shared_data);
    } catch (const VoyemuError &) {
        throw VoyemuError("JAVA_TOOLCHAIN", "single non-executable JAR required");
    }
}

void publish_tool_bytes(const std::filesystem::path &root, const std::filesystem::path &file,
                        std::string_view bytes, const std::string &sha,
                        const InstallationLocks *locks) {
    const auto tools = pinned_asset_cache(root);
    const Check need{"DOWNLOAD_CACHE"};

    need(file.parent_path() == tools &&
                 (file.extension() != ".jar" || file == tool_file(root, sha, ToolFile::jar)) &&
                 sha256_text(sha) && sha256_bytes(bytes) == sha,
         "derived file differs from pin");
    asset_path(file);
    (void)asset_workspace(root, tools);
    const auto directory = os::owned_file_object(tools, true).object;
    need(directory && os::trusted_directory(tools), "trusted tool directory required");
    const os::DirectoryLock lock(tools, std::chrono::steady_clock::now() + std::chrono::minutes(5));
    need(lock.status() == os::DirectoryLock::Status::held, "cannot lock asset store");
    const bool content = file == tool_file(root, sha, ToolFile::jar) ||
                         file == tool_file(root, sha, ToolFile::archive) ||
                         file == tool_file(root, sha, ToolFile::source) ||
                         file == tool_file(root, sha, ToolFile::module) ||
                         file == tool_file(root, sha, ToolFile::license) ||
                         file == tool_file(root, sha, ToolFile::observer);

    if (content) {
        check_tool_address(root, sha, file);
    }

    const auto writers = writer_lock(tools, file);

    if (content) {
        check_tool_address(root, sha, file);
    }

    const auto verify = [&](const auto &path) {
        asset_path(path);
        check_writer_lock(tools);

        need(os::owned_file_object(tools, true).object == directory &&
                     os::owned_file_object(path, false).object &&
                     std::filesystem::is_regular_file(std::filesystem::symlink_status(path)) &&
                     std::filesystem::hard_link_count(path) == 1 &&
                     std::filesystem::file_size(path) == bytes.size(),
             "ordinary derived file required");
        const auto epoch = cache_file_identity(path);
        check_payload(file, path);
        need(sha256_file(path) == sha && cache_file_identity(path) == epoch,
             "derived file conflict");
    };

    if (!std::filesystem::exists(std::filesystem::symlink_status(file))) {
        AssetStage stage{tool_stage(root), {}};
        stage.identity = os::owned_file_object(stage.path, true).object;
        const auto part = stage.path / "payload";
        os::ExclusiveFile output(part, false, os::ExclusiveFile::Owner::current_user);
        need(output.open() && output.write(bytes.data(), bytes.size()) && output.sync() &&
                     output.close(),
             "derived file write failed");
        verify(part);
        ToolClaim claim;

        if (content) {
            claim.acquire(root, sha, file, stage.path);
        }

        if (writers) {
            writers->verify();
        }

        if (locks) {
            locks->verify();
        }

        // A bootstrap publisher may have won since our initial check. Verify
        // that object below just as strictly as our own, without replacing it.
        need(os::rename_exclusive(part, file) || std::filesystem::exists(file),
             "exclusive derived file publication failed");
    }

    verify(file);
}

namespace {
DownloadedBlob install_file(const std::filesystem::path &root, const std::filesystem::path &file,
                            const DownloadPin &pin, bool offline, std::uint64_t reserve,
                            const DownloadTransport &transport, bool release,
                            const std::function<void(const std::filesystem::path &)> &inspect,
                            bool executable = false, bool native = false) {
    validate_download_pin(pin);
    const auto tools = pinned_asset_cache(root);
    asset_path(file);
    const auto workspace = asset_workspace(root, tools);
    const auto &tmp = workspace.tmp;
    const Check need{"DOWNLOAD_CACHE"};

    for (const auto &path : {root, tools.parent_path(), tools}) {
        need(os::create_private_directory(path) && os::trusted_directory(path),
             "trusted asset root required");
    }

    const auto directory = os::owned_file_object(tools, true).object;
    need(directory.has_value(), "owned asset directory required");
    const os::DirectoryLock lock(tools, std::chrono::steady_clock::now() + std::chrono::minutes(5));
    need(lock.status() == os::DirectoryLock::Status::held &&
                 os::owned_file_object(tools, true).object == directory,
         "cannot lock asset store");

    check_tool_address(root, pin.sha256, file);

    if (file.parent_path() != tools) {
        need(file == tools / "downloads/sources" / pin.sha256, "unsupported tool directory");

        for (const auto &path : {tools / "downloads", file.parent_path()}) {
            need(os::create_private_directory(path) && os::trusted_directory(path),
                 "trusted component source directory required");
        }
    }

    const auto writers = writer_lock(tools, file);
    check_tool_address(root, pin.sha256, file);
    const auto validate = [&](const std::filesystem::path &path) {
        asset_path(path);

        check_payload(file, path);

        need(os::owned_file_object(path, false).object &&
                     std::filesystem::is_regular_file(std::filesystem::symlink_status(path)) &&
                     std::filesystem::hard_link_count(path) == 1 &&
                     std::filesystem::file_size(path) <= pin.maximum_bytes,
             "ordinary bounded tool file required");

        if (inspect) {
            inspect(path);
        }
    };

    if (std::filesystem::exists(std::filesystem::symlink_status(file))) {
        const auto epoch = cache_file_identity(file);
        validate(file);

        return download_asset_file(pin, file, tmp, true, reserve, {}, [&](const auto &path) {
            check_tool_address(root, pin.sha256, file);
            need(os::owned_file_object(tools, true).object == directory &&
                         cache_file_identity(path) == epoch,
                 "asset changed during reuse");
        });
    }

    auto fetch = transport;

    if (const auto local = release ? local_asset(root, pin.sha256) : std::nullopt) {
        asset_path(*local);
        const Check valid{"ASSET_LOCAL"};
        valid(std::filesystem::is_regular_file(*local) &&
                      std::filesystem::hard_link_count(*local) == 1 &&
                      std::filesystem::file_size(*local) <= pin.maximum_bytes &&
                      sha256_file(*local) == pin.sha256,
              "ordinary local asset required");
        fetch = [source = *local, valid](const DownloadPin &, const DownloadSink &sink) {
            const auto epoch = cache_file_identity(source);
            std::ifstream in(source, std::ios::binary);
            std::array<char, 65536> buffer;

            while (in.read(buffer.data(), buffer.size()) || in.gcount()) {
                sink({buffer.data(), static_cast<std::size_t>(in.gcount())});
            }

            valid(in.eof() && !in.bad() && cache_file_identity(source) == epoch,
                  "local asset changed during installation");
        };
        offline = false; // The transport above reads only the selected local file.
    }

    AssetStage stage{};

    if (!offline) {
        stage.path = tool_stage(root);
        stage.identity = os::owned_file_object(stage.path, true).object;
        need(stage.identity.has_value(), "private stage disappeared");
    }

    std::optional<ToolClaim> claim;
    const auto check = [&](const std::filesystem::path &path) {
        if (path == file) {
            claim.reset(); // The final name now excludes other roles, even if inspect exits.
        }

        if (stage.identity) {
            asset_path(stage.path);
            need(os::owned_file_object(stage.path, true).object == stage.identity,
                 "asset staging changed");
        }

        asset_path(tools);
        need(os::owned_file_object(tools, true).object == directory, "asset directory changed");
        validate(path);

        if (path != file && !std::filesystem::exists(file)) {
            claim.emplace().acquire(root, pin.sha256, file, stage.path);
        }

        if (writers) {
            writers->verify();
        }
    };
    try {
        const auto result = download_asset_file(pin, file, offline ? tmp : stage.path, offline,
                                                reserve, fetch, check, executable);
        check(file);

        return result;
    } catch (const DownloadHttpError &error) {
        if (!release || native || error.status() != 404) {
            throw;
        }

        auto names = download_names(pin);
        names["url"] = pin.url;
        throw cli::LocalizedError("ASSET_MISSING", "error.asset_missing", progress::named(names));
    }
}
} // namespace

DownloadedBlob download_tool(const DownloadPin &pin, const std::filesystem::path &root,
                             bool offline, std::uint64_t reserve,
                             const DownloadTransport &transport, ToolFile role,
                             std::uint64_t exact_bytes) {
    return install_file(root, tool_file(root, pin.sha256, role), pin, offline, reserve, transport,
                        false, [&](const auto &file) {
                            if (exact_bytes && std::filesystem::file_size(file) != exact_bytes) {
                                throw VoyemuError("FETCH_COMPONENT",
                                                  "exact archive bytes differ before publication");
                            }
                        });
}

std::filesystem::path install_pinned_asset(const std::filesystem::path &root,
                                           const DownloadPin &pin, bool offline,
                                           std::uint64_t reserve,
                                           const DownloadTransport &transport, ToolFile role) {
    const auto file = tool_file(root, pin.sha256, role);
    const auto inspect = [&](const std::filesystem::path &path) {
        if (role == ToolFile::module || role == ToolFile::e2fs) {
            const Check valid{role == ToolFile::module ? "QNX_GUEST_MODULES" : "E2FS_HELPER"};
            valid(sha256_file(path) == pin.sha256, "installed component differs from pin");

            if (role == ToolFile::e2fs) {
                valid(os::host_windows || (os::has_execute_permission(path) &&
                                           std::filesystem::status(path).permissions() ==
                                                   std::filesystem::perms::owner_all),
                      "unsafe helper mode");
            }
        }
    };

    install_file(root, file, pin, offline, reserve, transport, true, inspect,
                 role == ToolFile::e2fs);
    record_local_asset_use(root, pin.sha256);

    return file;
}

std::filesystem::path
install_android_asset(const std::filesystem::path &root, const DownloadPin &pin, bool offline,
                      std::uint64_t reserve, const DownloadTransport &transport,
                      std::string_view output,
                      const std::function<void(const std::filesystem::path &)> &inspect) {
    const auto file = android_asset_path(root, pin.sha256, output);

    install_file(
            root, file, pin, offline, reserve, transport, true,
            [&](const auto &path) {
                check_android_file(path, pin.sha256, output.empty());

                if (inspect) {
                    inspect(path);
                }
            },
            false, !output.empty());

    return file;
}

LocalAssetUse::LocalAssetUse(const std::filesystem::path &root)
    : root_(root), previous_(current_use) {
    current_use = this;
}

LocalAssetUse::~LocalAssetUse() {
    current_use = previous_;
}

void LocalAssetUse::retain(const Json &receipt) {
    if (!receipt.contains("unpublished_assets")) {
        return;
    }

    const auto &pins = receipt.at("unpublished_assets");
    const Check require{"ASSET_LOCAL"};
    require(pins.is_array() && !pins.empty(), "invalid unpublished asset provenance");

    for (const auto &pin : pins) {
        require(pin.is_string() && sha256_text(pin.get_ref<const std::string &>()),
                "invalid unpublished asset pin");
        used_.insert(pin.get_ref<const std::string &>());
    }
}

void LocalAssetUse::save(Json &receipt) const {
    if (!used_.empty()) {
        receipt["unpublished_assets"] = used_;
    }
}

void record_local_asset_use(const std::filesystem::path &root, std::string_view sha) {
    if (current_use && current_use->root_ == root && local_asset(root, sha)) {
        current_use->used_.emplace(sha);
    }
}

bool upgrade_refuses_unpublished_assets() {
    const char *const requested = std::getenv("VOYEMU_UPGRADE_PUBLISHED_ONLY");

    return requested != nullptr && *requested != '\0' && std::string_view(requested) != "0";
}

void LocalAssetUse::refuse_unpublished_upgrade(std::string_view operation) const {
    if (!used_.empty() && upgrade_refuses_unpublished_assets()) {
        throw VoyemuError("ASSET_UNPUBLISHED",
                          std::string(operation) +
                                  " would keep locally built assets that CI has not published");
    }
}
} // namespace voyemu

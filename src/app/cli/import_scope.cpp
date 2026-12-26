#include "import_scope.hpp"
#include "core/process.hpp"
#include "error.hpp"
#include "os/process.hpp"
#include "owner_update_archive.hpp"
#include "profile_originals.hpp"
#include "quickboot.hpp"
#include <cstdlib>
#include <map>

namespace voyemu::cli {
namespace {
constexpr auto variable = "VOYEMU_ORIGINALS_DIR";
// Acquisition is synchronous. Only the calling thread may borrow the command's lock.
thread_local ImportIntermediates *current = nullptr;

std::unique_ptr<os::FileLock> acquire(const std::filesystem::path &root, std::string_view profile,
                                      bool exclusive) {
    if (!valid_profile_name(profile) || !root.is_absolute() ||
        std::filesystem::canonical(root) != root) {
        throw VoyemuError("FETCH_ROOT", "canonical root and safe profile required");
    }

    const auto cache = root / ".local/profiles";
    profile_originals_ordinary(cache);
    ensure_private_directory(cache);
    auto lock = std::make_unique<os::FileLock>(cache / (std::string(profile) + ".fetch.lock"),
                                               exclusive);

    if (!lock->held()) {
        throw VoyemuError("FETCH_BUSY", "another command is using this profile's imports");
    }

    return lock;
}
} // namespace

ImportIntermediates::ImportIntermediates(const std::filesystem::path &root,
                                         std::string_view profile,
                                         const std::filesystem::path &kit_originals)
    : directory_(root / ".local/profiles" / std::string(profile)), kit_(!kit_originals.empty()) {
    if (current) {
        throw VoyemuError("FETCH_BUSY", "nested command source");
    }

    lock_ = acquire(root, profile, !kit_);

    if (const auto *value = std::getenv(variable)) {
        previous_ = value;
    }

    if (!os::set_environment_variable(variable, kit_originals.string())) {
        throw VoyemuError("SOURCE_ARGUMENT", "cannot select the command source");
    }

    current = this;
}

ImportIntermediates::~ImportIntermediates() {
    release();
    current = nullptr;
    os::set_environment_variable(variable, previous_);
}

bool ImportIntermediates::active(const std::filesystem::path &root, std::string_view profile) {
    return current && current->directory_ == root / ".local/profiles" / std::string(profile);
}

std::unique_ptr<os::FileLock> ImportIntermediates::writer(const std::filesystem::path &root,
                                                          std::string_view profile) {
    if (active(root, profile)) {
        if (current->kit_) {
            throw VoyemuError("FETCH_OUTPUT", "cannot import into a read-only kit");
        }

        return {};
    }

    return acquire(root, profile, true);
}

void ImportIntermediates::prepare_parent(const std::filesystem::path &directory) {
    if (directory == directory_.parent_path() || std::filesystem::exists(directory)) {
        return;
    }

    prepare_parent(directory.parent_path());

    if (std::filesystem::create_directory(directory)) {
        objects_.push_back({directory, owner_update_directory_identity(directory), true});
        ensure_private_directory(directory);
    }
}

bool ImportIntermediates::publish(const std::filesystem::path &from,
                                  const std::filesystem::path &to) {
    return publish_owned(from, to, false);
}

bool ImportIntermediates::publish_scatter(const std::filesystem::path &from,
                                          const std::filesystem::path &to) {
    return publish_owned(from, to, true);
}

bool ImportIntermediates::publish_owned(const std::filesystem::path &from,
                                        const std::filesystem::path &to, bool scatter) {
    if (!current) {
        ensure_private_directory(to.parent_path());

        return os::rename_exclusive(from, to);
    }

    const auto relative = to.lexically_relative(current->directory_);

    if (current->kit_ || relative.empty() || *relative.begin() == ".." ||
        to.lexically_normal() != to) {
        throw VoyemuError("FETCH_OUTPUT", "publication outside the selected profile");
    }

    profile_originals_ordinary(to);
    current->prepare_parent(to.parent_path());

    // Capture only private staged objects. A directory rename may carry originals, receipts
    // and nested directories. Never enumerate the destination to infer ownership.
    std::vector<Object> staged;
    const auto record = [&](const auto &path, const auto &target) {
        const bool directory = std::filesystem::is_directory(std::filesystem::symlink_status(path));
        staged.push_back(
                {target,
                 directory ? owner_update_directory_identity(path) : cache_file_identity(path),
                 directory});
    };
    record(from, to);

    if (staged.front().directory) {
        for (const auto &entry : std::filesystem::recursive_directory_iterator(from)) {
            record(entry.path(), to / entry.path().lexically_relative(from));
        }
    }

    if (scatter && current->scatter_.empty()) {
        current->scatter_parent_ = to == current->directory_
                                           ? staged.front().identity
                                           : owner_update_directory_identity(current->directory_);
    }

    auto &owned = scatter ? current->scatter_ : current->objects_;
    const auto first = owned.size();
    owned.insert(owned.end(), std::make_move_iterator(staged.begin()),
                 std::make_move_iterator(staged.end()));

    if (!os::rename_exclusive(from, to)) {
        owned.resize(first);

        return false;
    }

    // Renaming a single file can change its ctime. Children of a renamed directory
    // keep their staged stamps, so even a replacement during publication is not ours.
    auto &published = owned[first];

    if (!published.directory) {
        const auto stamp = cache_file_identity(to);

        if (!same_file_object(published.identity, stamp)) {
            throw VoyemuError("FETCH_OUTPUT", "published input replaced");
        }

        published.identity = stamp;
    }

    return true;
}

Json ImportIntermediates::Object::stamp(const std::filesystem::path &at) const {
    return directory ? owner_update_directory_identity(at) : cache_file_identity(at);
}

void ImportIntermediates::detach_scatter() {
    // Only staged records confer ownership. Reject additions as well as replacements before
    // moving a directory: a retained companion or a prefix from another command is not ours.
    std::map<std::filesystem::path, Object *> recorded;

    for (auto &object : scatter_) {
        profile_originals_ordinary(object.path);

        if (object.stamp(object.path) != object.identity ||
            !recorded.emplace(object.path, &object).second) {
            return;
        }
    }

    for (const auto &object : scatter_) {
        if (object.directory && object.path != directory_) {
            for (const auto &entry : std::filesystem::directory_iterator(object.path)) {
                if (!recorded.contains(entry.path())) {
                    return;
                }
            }
        }
    }

    // Reverse publication order leaves only a complete prefix at each interruption point.
    // Never fall back to deleting active children if an exclusive rename fails.
    if (const auto root = recorded.find(directory_); root != recorded.end()) {
        objects_.push_back(*root->second); // Non-recursive removal only, after the children.
    }

    const auto prefix = ".retired-" + random_token() + "-";

    for (const auto *name :
         {"owner-inputs.json", "ext4-extraction.json", "owner-update.json", "qnx", "originals"}) {
        const auto source = directory_ / name;
        const auto found = recorded.find(source);

        if (found == recorded.end()) {
            continue;
        }

        const auto target = directory_.parent_path() / (prefix + name);
        auto &top = *found->second;

        if (owner_update_directory_identity(directory_) != scatter_parent_ ||
            top.identity != top.stamp(source) || !os::rename_exclusive(source, target)) {
            return;
        }

        const auto stamp = top.stamp(target);

        if (top.directory ? top.identity != stamp : !same_file_object(top.identity, stamp)) {
            return;
        }

        top.identity = stamp;

        for (const auto &object : scatter_) {
            const auto relative = object.path.lexically_relative(source);

            if (!relative.empty() && *relative.begin() != "..") {
                objects_.push_back({object.path == source ? target : target / relative,
                                    object.identity, object.directory});
            }
        }
    }
}

void ImportIntermediates::release() noexcept {
    if (!scatter_.empty()) {
        try {
            detach_scatter();
        } catch (const std::exception &) { /* Ignored: leave unverified publications intact. */
        }
    }

    for (auto it = objects_.rbegin(); it != objects_.rend(); ++it) {
        try {
            profile_originals_ordinary(it->path);

            if (it->identity == it->stamp(it->path)) {
                std::error_code ignored;
                std::filesystem::remove(it->path, ignored);
            }
        } catch (const std::exception &) { /* Ignored: never remove an unverified object. */
        }
    }
}
} // namespace voyemu::cli

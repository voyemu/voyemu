#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

// The host primitives of the private JSON state store: private directories, an owned-file reader,
// the stamp of a published file and its atomic replacement. The store itself, its lock, its
// retries and its errors live once in core/model.cpp.
namespace voyemu::os {
// Creates the directory path private to the current user when it is absent: mode 0700 on POSIX,
// the private state security on Windows; true when it exists afterwards.
bool create_private_directory(const std::filesystem::path &path);

// Unlike create_private_directory, never accepts an existing entry.
bool create_private_directory_exclusive(const std::filesystem::path &path);
// An owned directory that other users cannot write on POSIX; checks the owner on Windows.
bool trusted_directory(const std::filesystem::path &path);

// The outcome of restrict_private_directory.
enum class PrivateDirectory {
    restricted,
    // The directory belongs to another user, or its owner cannot be read.
    foreign,
    // Its permissions cannot be closed to group and others.
    permissions_failed
};
// Requires the existing directory path to belong to the current user and closes it to others:
// POSIX checks the owner uid and sets mode 0700; Windows checks the owner SID on a handle and keeps
// the private DACL that creation gave the directory.
PrivateDirectory restrict_private_directory(const std::filesystem::path &path);

// An ordinary single-link file of the current user read whole without following a final link.
struct StateRead {
    enum class Status {
        read,
        // The file cannot be opened.
        absent,
        // A directory, a link or a special file.
        irregular,
        // The file has another name as well.
        linked,
        // The file belongs to another user, or its owner cannot be read.
        foreign,
        // The file holds more than the limit, before or while reading.
        oversized,
        failed
    } status = Status::absent;
    std::string bytes;
};
StateRead read_state_file(const std::filesystem::path &path, std::size_t limit);

// The incarnation and the last change of an ordinary single-link file of the current user.
struct StateStamp {
    // The volume, the file index and, where the host keeps one, the creation time: equal only for
    // the same file incarnation.
    std::uint64_t volume = 0, index = 0;
    std::int64_t created = 0;
    std::uint64_t bytes = 0;
    std::int64_t modified = 0, changed = 0;
    std::uint32_t attributes = 0;
    bool operator==(const StateStamp &) const = default;

    bool same_incarnation(const StateStamp &other) const {
        return volume == other.volume && index == other.index && created == other.created;
    }
};
// The stamp of path without following a final link; none when path is absent, not an ordinary
// file with one link, foreign or, on Windows, read-only.
std::optional<StateStamp> state_stamp(const std::filesystem::path &path);

// The outcome of replace_state_file.
struct StateReplacement {
    enum class Status {
        replaced,
        // Another opener of to holds it and may release it soon: the Windows sharing rules.
        busy,
        failed
    } status = Status::failed;
    // errno or GetLastError() of the failed call.
    unsigned long error = 0;
};
// Atomically replaces to with from in the same directory and flushes the new directory entry to the
// device: rename and fsync of the directory on POSIX, a write-through move on Windows.
StateReplacement replace_state_file(const std::filesystem::path &from,
                                    const std::filesystem::path &to);
} // namespace voyemu::os

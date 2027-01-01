#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace voyemu::os {
// Atomically renames from to to only when to does not exist; false leaves errno or
// GetLastError() describing the failure.
bool rename_exclusive(const std::filesystem::path &from, const std::filesystem::path &to);
// Reports a destination collision from the rename itself, without a second lookup.
bool rename_exclusive(const std::filesystem::path &from, const std::filesystem::path &to,
                      bool &collision);
// Check execute access to an already verified file without running it. Windows has no POSIX mode.
#ifdef _WIN32
inline bool has_execute_permission(const std::filesystem::path &) {
    return true;
}

// Supplies a normalized absolute path to a Unicode Win32 filesystem call.
// Extended syntax keeps deeply nested private workspaces independent of MAX_PATH.
std::wstring win32_file_path(const std::filesystem::path &path);
#else
bool has_execute_permission(const std::filesystem::path &path);
// Atomically exchanges two existing paths; Windows has no equivalent.
bool exchange_paths(const std::filesystem::path &first, const std::filesystem::path &second);
#endif

// Keep extended syntax local to filesystem operations, never in stored paths or comparisons.
inline std::filesystem::path filesystem_call_path(const std::filesystem::path &path) {
#ifdef _WIN32
    return win32_file_path(path);
#else
    return path;
#endif
}

// Creates a new private file for writing; open() is false when path already exists or cannot be
// created. The destructor closes a file that close() did not.
class ExclusiveFile {
public:
    enum class Owner {
        default_owner,
        current_user
    };

    enum class Retention {
        ordinary,
        while_open
    };

    explicit ExclusiveFile(const std::filesystem::path &path, bool share_read = false,
                           Owner owner = Owner::default_owner);
    ExclusiveFile(const std::filesystem::path &path, bool share_read, Owner owner,
                  Retention retention);
    // Removes an unchanged file unless a writer with Retention::while_open still holds it.
    static void rotate_closed(const std::filesystem::path &path,
                              std::filesystem::file_time_type modified);
    ~ExclusiveFile();
    ExclusiveFile(const ExclusiveFile &) = delete;
    ExclusiveFile &operator=(const ExclusiveFile &) = delete;
    bool open() const;

    // Whether creation lost this name to a collision or a concurrent rotation.
    bool already_exists() const {
        return exists_;
    }

    // Writes every byte; false on the first failed or empty write.
    bool write(const void *data, std::size_t size);
    // Flushes file data and metadata to the device.
    bool sync();
    bool close();

private:
    std::intptr_t handle_;
    bool exists_ = false;
};
// Non-blocking advisory lock on path, created if absent: shared holders exclude an exclusive
// one. held() is false while another holder conflicts; any other failure to open or lock path,
// such as a file of another user, throws LOCK_FILE naming path and its cause. The OS releases the
// lock when the holder closes it or exits.
class FileLock {
public:
    // Byte-range locks interoperate with CMake file(LOCK) and Java FileChannel.lock.
    enum class Protocol {
        native,
        byte_range
    };
    FileLock(const std::filesystem::path &path, bool exclusive,
             Protocol protocol = Protocol::native);
    ~FileLock();
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;
    bool held() const;
    // Compare the locked handle with the current entry, not just two path lookups.
    bool holds(const struct FileObject &object) const;

private:
    std::intptr_t handle_;
};
// Exclusive lock of a directory that the readers and writers of its files take in turn until
// deadline: the threads of this process queue in arrival order and processes wait blocked in the
// kernel, so a holder that releases and takes the lock again does not starve a waiter. The OS
// releases the lock when its holder exits. POSIX locks the directory with flock; Windows, which
// cannot lock a directory, waits for a named mutex of the canonical directory and the current
// user. The lock is not recursive, and its holder releases it in the thread that took it.
class DirectoryLock {
public:
    enum class Status {
        held,
        timeout,
        // The directory cannot be opened.
        unavailable,
        // The directory cannot be locked.
        failed
    };

    DirectoryLock(const std::filesystem::path &directory,
                  std::chrono::steady_clock::time_point deadline);
    ~DirectoryLock();
    DirectoryLock(const DirectoryLock &) = delete;
    DirectoryLock &operator=(const DirectoryLock &) = delete;
    Status status() const;

private:
    // Waits until this holder is the first in the arrival order of the threads of this process
    // waiting for the key device_, inode_; false at deadline.
    bool enter_queue(std::chrono::steady_clock::time_point deadline);
    // Releases the host lock and leaves the arrival order.
    void leave_queue();
    void release_handle();

    // The directory descriptor on POSIX, the mutex handle on Windows.
    std::intptr_t handle_ = -1;
    Status status_ = Status::failed;
    // The directory identity on POSIX, the leading bytes of the mutex name digest on Windows.
    std::uint64_t device_ = 0, inode_ = 0, ticket_ = 0;
};
// Creates an empty file at path owned by and private to the current user: the private state
// security of Voyemu on Windows, mode 0600 elsewhere; false when path exists or cannot be created.
bool create_private_file(const std::filesystem::path &path);
// Opens a new private file for reading and writing as a binary stdio stream; null when path
// already exists or cannot be created.
std::FILE *open_exclusive_stream(const std::filesystem::path &path);
// Opens path as a binary stdio stream for reading or for writing (writable); Windows shares read
// and denies other writers while the stream is open, POSIX stdio has no sharing mode.
std::FILE *open_shared_read_stream(const std::filesystem::path &path, bool writable);
// Sets the size of the file behind stream, whose buffer the caller flushed; false on failure.
bool truncate_stream(std::FILE *stream, std::uint64_t bytes);
// Flushes the file behind stream, whose buffer the caller flushed, to the device; false on failure.
bool sync_stream(std::FILE *stream);
// The outcome of create_junction.
enum class JunctionResult {
    created,
    // The host has no junctions.
    unsupported,
    // link already exists.
    exists,
    // target does not fit a reparse point; the empty link directory remains.
    target_too_long,
    // Setting the reparse point failed; no link remains.
    failed
};
// Creates link as a directory junction to target, which needs no symlink privilege; throws
// std::filesystem::filesystem_error when the link directory cannot be created.
JunctionResult create_junction(const std::filesystem::path &target,
                               const std::filesystem::path &link);
// The volume and the file index that tell a file apart from every other on the host.
struct FileObject {
    std::uint64_t volume = 0, index = 0;
    bool operator==(const FileObject &) const = default;
};
// Whether path could be opened, and its FileObject when it is a directory or an ordinary file
// with one link, not a reparse point, and on POSIX owned by the effective user (Windows callers
// check the owner on a handle). POSIX inspects path without opening it, so opened stays true.
struct OwnedFileObject {
    bool opened = false;
    std::optional<FileObject> object;
};
OwnedFileObject owned_file_object(const std::filesystem::path &path, bool directory);
// Whether path is owned by the effective user and closed to group and others, and a directory when
// directory is set; true on Windows, whose callers check owners on handles.
bool private_to_user(const std::filesystem::path &path, bool directory);
// Whether path lies on a volume that clones files by reference: APFS on macOS, none elsewhere.
bool cloning_volume(const std::filesystem::path &path);
// Clones the file at from to the fresh name to without following links; false when the host or
// volume cannot clone.
bool clone_file(const std::filesystem::path &from, const std::filesystem::path &to);
// Identity and change times of a readable update input, including on nonlocal mounts.
struct EntryStamp {
    FileObject object;
    std::uint64_t bytes;
    std::int64_t modified, modified_fraction, changed, changed_fraction;
    bool operator==(const EntryStamp &) const = default;

    // Only a known mount may assign a new index to the same name on another lookup.
    // Handle-to-handle rechecks always use the full equality above.
    bool same_lookup(EntryStamp other, std::optional<std::uint64_t> volatile_volume) const {
        if (object.volume == volatile_volume && other.object.volume == volatile_volume) {
            other.object.index = object.index;
        }

        return *this == other;
    }
};
// A directory or a regular, single-link file, with no ownership or volume UUID requirement.
std::optional<EntryStamp> entry_stamp(const std::filesystem::path &path, bool directory);
// A read-only nonlocal macFUSE volume can assign synthetic indices to pathname lookups.
std::optional<std::uint64_t> volume_with_volatile_lookup_indices(const std::filesystem::path &path);
// A file opened for positional reads and writes, closed with the object.
class PositionalFile {
public:
    // Keep an untrusted input's ancestors ordinary while opening the leaf read-only.
    enum class Parents {
        NoLinks
    };

    PositionalFile(const std::filesystem::path &path, bool writable);
    PositionalFile(const std::filesystem::path &path, Parents);
    ~PositionalFile();
    PositionalFile(const PositionalFile &) = delete;
    PositionalFile &operator=(const PositionalFile &) = delete;
    bool open() const;
    // The FileObject of the opened file; none when it cannot be read.
    std::optional<FileObject> object() const;
    std::optional<EntryStamp> stamp() const;
    // Reads or writes exactly size bytes at offset, retrying interruptions.
    bool read(std::uint64_t offset, char *data, std::size_t size) const;
    bool write(std::uint64_t offset, const char *data, std::size_t size);
    bool sync();

private:
    std::intptr_t handle_;
};
// The outcome of create_sparse_file.
enum class SparseFile {
    created,
    // The name exists or cannot be created.
    create_failed,
    // The file was created but could not take its extent; it is removed again.
    extent_failed
};
// Creates a new private sparse file of bytes at path and flushes it to the device.
SparseFile create_sparse_file(const std::filesystem::path &path, std::uint64_t bytes);
// The outcome of sync_file.
enum class FileSync {
    synced,
    open_failed,
    // Flushing or closing the file failed.
    sync_failed
};
// Flushes the data and metadata of the existing file at path to the device.
FileSync sync_file(const std::filesystem::path &path);
// Makes the names created, removed or renamed in the existing directory at path durable: an fsync
// of the directory on POSIX. Win32 has no directory flush; there the creating and renaming calls of
// os/ commit the entry before they return, through FILE_FLAG_WRITE_THROUGH, MOVEFILE_WRITE_THROUGH
// and the NTFS metadata journal, so the call only checks that path is a directory. False on
// failure.
bool sync_directory(const std::filesystem::path &path);
// The outcome of publish_new_name.
enum class Publication {
    published,
    // to exists or from cannot take its name.
    publish_failed,
    // POSIX published to as a second link but cannot remove from.
    release_failed
};
// Gives the file at from the new name to, failing when to exists: a move on Windows, a hard link
// and the removal of from on POSIX.
Publication publish_new_name(const std::filesystem::path &from, const std::filesystem::path &to);
// Adds link as a second name for existing; fails when link exists.
bool link_exclusive(const std::filesystem::path &existing, const std::filesystem::path &link);
// Atomically replaces to with from, durably where the host supports it; false on failure.
bool replace_file(const std::filesystem::path &from, const std::filesystem::path &to);
// Replaces the name while existing mappings of both files stay valid.
std::error_code replace_mapped_file(const std::filesystem::path &from,
                                    const std::filesystem::path &to);
// Sets the size of an existing file to bytes, as std::filesystem::resize_file does, throwing
// std::filesystem::filesystem_error on failure; growth leaves a sparse zero-filled hole where the
// filesystem supports one. The libc++ resize_file narrows the size to a 32-bit off_t on Windows.
void resize_file(const std::filesystem::path &path, std::uint64_t bytes);
// Whether path is a Windows reparse point; POSIX symlinks are checked through symlink_status.
bool reparse_point(const std::filesystem::path &path);
// Whether path belongs to another user than the effective one; false on Windows, whose callers
// check the owner on an open handle.
bool foreign_owner(const std::filesystem::path &path);
// The bytes of an ordinary file with one link at path, without following a final link, owned by the
// effective user on POSIX, read with one call of at most limit bytes; none when any of that fails.
std::optional<std::string> read_private_file(const std::filesystem::path &path, std::size_t limit);
// An ordinary single-link file of the current user, not a link, of 1 to limit bytes, read whole.
struct OwnedFile {
    enum class Status {
        read,
        // The file cannot be opened.
        absent,
        // The file is foreign, linked, of another type or of another size.
        foreign,
        // The owner cannot be read (Windows).
        unverifiable,
        // The file ended before its size.
        truncated
    } status = Status::absent;
    std::string bytes;
};
OwnedFile read_owned_file(const std::filesystem::path &path, std::size_t limit);
// The home directory of the user: USERPROFILE on Windows, HOME elsewhere; empty when unset.
std::filesystem::path home_directory();

// Resolve a home alias, never links inside the private directories below it.
inline std::filesystem::path canonical_home_directory() {
    const auto home = home_directory();
    std::error_code error;

    return home.is_absolute() ? std::filesystem::canonical(home, error) : std::filesystem::path{};
}

// Whether the standard error stream of this process is an interactive terminal.
bool error_terminal();

// True for the volume root of an absolute path: / on POSIX, a drive root such as C:\ or a UNC share
// root such as \\server\share on Windows. Ancestor walks over an absolute path stop there without
// inspecting it: its attributes describe the mount rather than the path (Wine reports Z:\ as a
// reparse point, and the server part of a UNC path has no attributes at all).
inline bool volume_root(const std::filesystem::path &path) {
    if (!path.is_absolute()) {
        return false;
    }

    const auto name = path.root_name().native();
    const auto separator = [](auto c) {
        return c == '/' || c == '\\';
    };
    const bool unc = name.size() > 2 && separator(name[0]) && separator(name[1]);
    std::size_t parts = 0;

    for (const auto &part : path.relative_path()) {
        if (!part.empty()) {
            ++parts;
        }
    }

    return parts == 0 || (unc && parts == 1);
}

// The path and each ancestor above it, nearest first, for ancestor symlink and reparse checks: an
// absolute walk ends below its volume root, a relative one at its first component.
inline std::vector<std::filesystem::path> ancestors(const std::filesystem::path &path) {
    std::vector<std::filesystem::path> result;

    for (auto at = path; !at.empty() && !volume_root(at); at = at.parent_path()) {
        result.push_back(at);

        if (at == at.parent_path()) {
            break;
        }
    }

    return result;
}

// Whether path or an ancestor below its volume root is a symlink.
inline bool linked_ancestor(const std::filesystem::path &path) {
    for (const auto &at : ancestors(path)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
            return true;
        }
    }

    return false;
}
} // namespace voyemu::os

#include "cli_messages.hpp"
#include "fs.hpp"
#include "os/current_user_windows.hpp"
#include "os/digest.hpp"
#include "os/private_state_security.hpp"
#include <cstdlib>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#include <vector>

#include <algorithm>
#include <chrono>

#include <fcntl.h>

#include <io.h>

#include <share.h>

#include <sys/stat.h>
#include <system_error>
#include <winioctl.h>

namespace voyemu::os {
namespace {
[[noreturn]] void lock_file_failed(const std::filesystem::path &path, DWORD error) {
    throw cli::LocalizedError("LOCK_FILE", "error.lock_file",
                              {{"path", path.string()},
                               {"cause", std::system_category().message(static_cast<int>(error))}});
}

std::optional<EntryStamp> entry_stamp_of(HANDLE file, bool directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};

    if (file == INVALID_HANDLE_VALUE || GetFileType(file) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file, &info) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof basic) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (directory ? !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                   : (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                             info.nNumberOfLinks != 1)) {
        return std::nullopt;
    }

    return EntryStamp{{info.dwVolumeSerialNumber,
                       (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow},
                      directory ? 0 : (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                      basic.LastWriteTime.QuadPart,
                      0,
                      basic.ChangeTime.QuadPart,
                      0};
}
} // namespace

std::wstring win32_file_path(const std::filesystem::path &path) {
    auto native = path.native();

    if (native.size() < MAX_PATH - 12 || !path.is_absolute() || path != path.lexically_normal() ||
        native.starts_with(L"\\\\?\\") || native.starts_with(L"\\\\.\\")) {
        return native;
    }

    native = std::filesystem::path(path).make_preferred().native();

    if (native.starts_with(L"\\\\")) {
        return L"\\\\?\\UNC\\" + native.substr(2);
    }

    return L"\\\\?\\" + native;
}

bool rename_exclusive(const std::filesystem::path &from, const std::filesystem::path &to) {
    bool collision;

    return rename_exclusive(from, to, collision);
}

bool rename_exclusive(const std::filesystem::path &from, const std::filesystem::path &to,
                      bool &collision) {
    const auto source = win32_file_path(from), destination = win32_file_path(to);
    // Without MOVEFILE_REPLACE_EXISTING the move fails when the destination exists.
    const bool renamed = ::MoveFileExW(source.c_str(), destination.c_str(),
                                       MOVEFILE_WRITE_THROUGH) != 0;
    const auto error = renamed ? ERROR_SUCCESS : ::GetLastError();

    collision = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;

    return renamed;
}

ExclusiveFile::ExclusiveFile(const std::filesystem::path &path, bool share_read, Owner owner)
    : ExclusiveFile(path, share_read, owner, Retention::ordinary) {}

ExclusiveFile::ExclusiveFile(const std::filesystem::path &path, bool share_read, Owner owner,
                             Retention) {
    std::optional<detail::PrivateStateSecurity> security;

    if (owner == Owner::current_user) {
        security.emplace();
    }

    handle_ = reinterpret_cast<std::intptr_t>(::CreateFileW(
            win32_file_path(path).c_str(), GENERIC_WRITE, share_read ? FILE_SHARE_READ : 0,
            security ? &security.value().attributes : nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
            nullptr));

    if (!open()) {
        const auto error = ::GetLastError();
        exists_ = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
    }
}

void ExclusiveFile::rotate_closed(const std::filesystem::path &path,
                                  std::filesystem::file_time_type modified) {
    std::error_code ignored;

    if (std::filesystem::last_write_time(path, ignored) == modified && !ignored) {
        // ExclusiveFile holds a handle without FILE_SHARE_DELETE for its lifetime.
        ::DeleteFileW(win32_file_path(path).c_str());
    }
}

bool create_private_file(const std::filesystem::path &path) {
    detail::PrivateStateSecurity security;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, &security.attributes,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);

    return file != INVALID_HANDLE_VALUE && CloseHandle(file);
}

std::FILE *open_exclusive_stream(const std::filesystem::path &path) {
    const auto fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                           _S_IREAD | _S_IWRITE);
    auto *stream = fd >= 0 ? _fdopen(fd, "w+b") : nullptr;

    if (!stream && fd >= 0) {
        _close(fd);
    }

    return stream;
}

std::FILE *open_shared_read_stream(const std::filesystem::path &path, bool writable) {
    return _wfsopen(path.c_str(), writable ? L"wb" : L"rb", _SH_DENYWR);
}

bool truncate_stream(std::FILE *stream, std::uint64_t bytes) {
    return _chsize_s(_fileno(stream), static_cast<long long>(bytes)) == 0;
}

bool sync_stream(std::FILE *stream) {
    return _commit(_fileno(stream)) == 0;
}

OwnedFileObject owned_file_object(const std::filesystem::path &path, bool directory) {
    const auto handle = CreateFileW(
            win32_file_path(path).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);

    if (handle == INVALID_HANDLE_VALUE) {
        return {false, std::nullopt};
    }

    BY_HANDLE_FILE_INFORMATION info{};
    const bool valid = GetFileInformationByHandle(handle, &info) &&
                       !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                       (directory ? bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                                  : !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                                            info.nNumberOfLinks == 1);
    CloseHandle(handle);

    if (!valid) {
        return {true, std::nullopt};
    }

    return {true, FileObject{info.dwVolumeSerialNumber,
                             (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow}};
}

std::optional<std::string> read_private_file(const std::filesystem::path &path, std::size_t limit) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }

    struct Close {
        HANDLE file;

        ~Close() {
            CloseHandle(file);
        }
    } close{file};
    BY_HANDLE_FILE_INFORMATION info{};
    std::string data(limit, '\0');
    DWORD bytes = 0;

    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        !ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr)) {
        return std::nullopt;
    }

    data.resize(bytes);

    return data;
}

OwnedFile read_owned_file(const std::filesystem::path &path, std::size_t limit) {
    OwnedFile result;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        return result;
    }

    struct Close {
        HANDLE file;

        ~Close() {
            CloseHandle(file);
        }
    } close{file};
    BY_HANDLE_FILE_INFORMATION info{};

    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || !info.nFileSizeLow ||
        info.nFileSizeLow > limit) {
        result.status = OwnedFile::Status::foreign;

        return result;
    }

    CurrentUser user;

    if (user.read() != CurrentUser::Reading::read) {
        result.status = OwnedFile::Status::unverifiable;

        return result;
    }

    if (!owned_by(file, user.sid())) {
        result.status = OwnedFile::Status::foreign;

        return result;
    }

    result.bytes.resize(info.nFileSizeLow);
    std::size_t offset = 0;

    while (offset < result.bytes.size()) {
        DWORD count = 0;

        if (!ReadFile(file, result.bytes.data() + offset,
                      static_cast<DWORD>(result.bytes.size() - offset), &count, nullptr) ||
            !count) {
            result.status = OwnedFile::Status::truncated;

            return result;
        }

        offset += count;
    }

    result.status = OwnedFile::Status::read;

    return result;
}

std::filesystem::path home_directory() {
    const auto *home = _wgetenv(L"USERPROFILE");

    return home ? std::filesystem::path(home) : std::filesystem::path();
}

bool private_to_user(const std::filesystem::path &, bool) {
    return true;
}

bool cloning_volume(const std::filesystem::path &) {
    return false;
}

std::optional<std::uint64_t> volume_with_volatile_lookup_indices(const std::filesystem::path &) {
    return std::nullopt;
}

bool clone_file(const std::filesystem::path &, const std::filesystem::path &) {
    return false;
}

std::optional<EntryStamp> entry_stamp(const std::filesystem::path &path, bool directory) {
    const auto handle = CreateFileW(
            win32_file_path(path).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    const auto stamp = entry_stamp_of(handle, directory);

    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }

    return stamp;
}

namespace {
HANDLE open_ordinary_input(const std::filesystem::path &path) {
    if (!path.is_absolute() || path != path.lexically_normal() || !path.has_filename()) {
        return INVALID_HANDLE_VALUE;
    }

    const auto parents = ancestors(path.parent_path());
    struct OpenParents {
        std::vector<HANDLE> handles;

        ~OpenParents() {
            for (const auto handle : handles) {
                CloseHandle(handle);
            }
        }
    } held;
    held.handles.reserve(parents.size());

    // Parent handles share reads and writes. Denying delete prevents a directory replacement
    // between its reparse-point check and opening the leaf.
    for (auto it = parents.rbegin(); it != parents.rend(); ++it) {
        const auto parent = CreateFileW(win32_file_path(*it).c_str(), FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                        nullptr);

        if (parent == INVALID_HANDLE_VALUE) {
            return INVALID_HANDLE_VALUE;
        }

        held.handles.push_back(parent);

        if (!entry_stamp_of(parent, true)) {
            return INVALID_HANDLE_VALUE;
        }
    }

    return CreateFileW(win32_file_path(path).c_str(), GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}
} // namespace

PositionalFile::PositionalFile(const std::filesystem::path &path, bool writable)
    : handle_(reinterpret_cast<std::intptr_t>(
              CreateFileW(path.c_str(), GENERIC_READ | (writable ? GENERIC_WRITE : 0),
                          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT, nullptr))) {}

PositionalFile::PositionalFile(const std::filesystem::path &path, Parents)
    : handle_(reinterpret_cast<std::intptr_t>(open_ordinary_input(path))) {}

PositionalFile::~PositionalFile() {
    if (open()) {
        CloseHandle(reinterpret_cast<HANDLE>(handle_));
    }
}

bool PositionalFile::open() const {
    return reinterpret_cast<HANDLE>(handle_) != INVALID_HANDLE_VALUE;
}

std::optional<FileObject> PositionalFile::object() const {
    BY_HANDLE_FILE_INFORMATION info{};

    if (!open() || !GetFileInformationByHandle(reinterpret_cast<HANDLE>(handle_), &info)) {
        return std::nullopt;
    }

    return FileObject{info.dwVolumeSerialNumber,
                      (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow};
}

std::optional<EntryStamp> PositionalFile::stamp() const {
    return entry_stamp_of(reinterpret_cast<HANDLE>(handle_), false);
}

bool PositionalFile::read(std::uint64_t offset, char *data, std::size_t size) const {
    std::size_t done = 0;

    while (done < size) {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(offset + done);
        at.OffsetHigh = static_cast<DWORD>((offset + done) >> 32);
        DWORD count = 0;

        if (!ReadFile(reinterpret_cast<HANDLE>(handle_), data + done,
                      static_cast<DWORD>(std::min<std::size_t>(size - done, 1U << 30)), &count,
                      &at) ||
            !count) {
            return false;
        }

        done += count;
    }

    return true;
}

bool PositionalFile::write(std::uint64_t offset, const char *data, std::size_t size) {
    std::size_t done = 0;

    while (done < size) {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(offset + done);
        at.OffsetHigh = static_cast<DWORD>((offset + done) >> 32);
        DWORD count = 0;

        if (!WriteFile(reinterpret_cast<HANDLE>(handle_), data + done,
                       static_cast<DWORD>(std::min<std::size_t>(size - done, 1U << 30)), &count,
                       &at) ||
            !count) {
            return false;
        }

        done += count;
    }

    return true;
}

bool PositionalFile::sync() {
    return FlushFileBuffers(reinterpret_cast<HANDLE>(handle_)) != 0;
}

SparseFile create_sparse_file(const std::filesystem::path &path, std::uint64_t bytes) {
    detail::PrivateStateSecurity security;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, &security.attributes,
                                    CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        return SparseFile::create_failed;
    }

    DWORD returned = 0;
    LARGE_INTEGER length{};
    length.QuadPart = static_cast<LONGLONG>(bytes);
    const bool sparse = DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned,
                                        nullptr) != 0;
    const bool okay = sparse && SetFilePointerEx(file, length, nullptr, FILE_BEGIN) &&
                      SetEndOfFile(file) && FlushFileBuffers(file);

    if (!okay) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
    }

    CloseHandle(file);

    return okay ? SparseFile::created : SparseFile::extent_failed;
}

FileSync sync_file(const std::filesystem::path &path) {
    const auto handle = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (handle == INVALID_HANDLE_VALUE) {
        return FileSync::open_failed;
    }

    const auto synced = ::FlushFileBuffers(handle) != 0;
    const auto closed = ::CloseHandle(handle) != 0;

    return synced && closed ? FileSync::synced : FileSync::sync_failed;
}

bool sync_directory(const std::filesystem::path &path) {
    const auto attributes = ::GetFileAttributesW(win32_file_path(path).c_str());

    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

JunctionResult create_junction(const std::filesystem::path &target,
                               const std::filesystem::path &link) {
    if (!std::filesystem::create_directory(link)) {
        return JunctionResult::exists;
    }

    auto print = std::filesystem::path(target).make_preferred().wstring();

    if (print.size() >= 2000) {
        return JunctionResult::target_too_long;
    }

    auto substitute = L"\\??\\" + print;
    struct Junction {
        DWORD tag;
        WORD length, reserved, substitute_offset, substitute_length, print_offset, print_length;
        WCHAR paths[16384];
    } buffer{};
    buffer.tag = IO_REPARSE_TAG_MOUNT_POINT;
    buffer.substitute_length = WORD(substitute.size() * 2);
    buffer.print_offset = WORD((substitute.size() + 1) * 2);
    buffer.print_length = WORD(print.size() * 2);
    buffer.length = WORD(8 + (substitute.size() + print.size() + 2) * 2);

    if (buffer.length >= sizeof(buffer.paths)) {
        return JunctionResult::target_too_long;
    }

    std::copy(substitute.begin(), substitute.end(), buffer.paths);
    std::copy(print.begin(), print.end(), buffer.paths + substitute.size() + 1);
    const auto handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                    nullptr);
    DWORD returned = 0;
    const bool ok = handle != INVALID_HANDLE_VALUE &&
                    DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, &buffer, buffer.length + 8,
                                    nullptr, 0, &returned, nullptr);

    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }

    if (!ok) {
        std::filesystem::remove(link);

        return JunctionResult::failed;
    }

    return JunctionResult::created;
}

ExclusiveFile::~ExclusiveFile() {
    close();
}

bool ExclusiveFile::open() const {
    return reinterpret_cast<HANDLE>(handle_) != INVALID_HANDLE_VALUE;
}

bool ExclusiveFile::write(const void *data, std::size_t size) {
    const auto *cursor = static_cast<const char *>(data);

    while (size) {
        const auto chunk = static_cast<DWORD>(size < (1U << 30) ? size : (1U << 30));
        DWORD done = 0;

        if (!::WriteFile(reinterpret_cast<HANDLE>(handle_), cursor, chunk, &done, nullptr) ||
            !done) {
            return false;
        }

        cursor += done;
        size -= done;
    }

    return true;
}

bool ExclusiveFile::sync() {
    return ::FlushFileBuffers(reinterpret_cast<HANDLE>(handle_)) != 0;
}

bool ExclusiveFile::close() {
    if (!open()) {
        return true;
    }

    const bool closed = ::CloseHandle(reinterpret_cast<HANDLE>(handle_)) != 0;
    handle_ = reinterpret_cast<std::intptr_t>(INVALID_HANDLE_VALUE);

    return closed;
}

FileLock::FileLock(const std::filesystem::path &path, bool exclusive, Protocol)
    : handle_(reinterpret_cast<std::intptr_t>(::CreateFileW(
              win32_file_path(path).c_str(), GENERIC_READ | GENERIC_WRITE,
              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr))) {
    OVERLAPPED range{};

    // A sharing violation is a passing opener of the same file, like a conflicting holder.
    if (!held()) {
        if (const auto error = ::GetLastError(); error != ERROR_SHARING_VIOLATION) {
            lock_file_failed(path, error);
        }

        return;
    }

    if (!::LockFileEx(reinterpret_cast<HANDLE>(handle_),
                      (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0) | LOCKFILE_FAIL_IMMEDIATELY, 0, 1,
                      0, &range)) {
        const auto error = ::GetLastError();
        ::CloseHandle(reinterpret_cast<HANDLE>(handle_));
        handle_ = reinterpret_cast<std::intptr_t>(INVALID_HANDLE_VALUE);

        if (error != ERROR_LOCK_VIOLATION) {
            lock_file_failed(path, error);
        }
    }
}

FileLock::~FileLock() {
    if (held()) {
        ::CloseHandle(reinterpret_cast<HANDLE>(handle_));
    }
}

bool FileLock::held() const {
    return reinterpret_cast<HANDLE>(handle_) != INVALID_HANDLE_VALUE;
}

bool FileLock::holds(const FileObject &object) const {
    BY_HANDLE_FILE_INFORMATION info{};

    return held() && GetFileInformationByHandle(reinterpret_cast<HANDLE>(handle_), &info) &&
           info.nNumberOfLinks == 1 && info.dwVolumeSerialNumber == object.volume &&
           ((std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow) == object.index;
}

DirectoryLock::DirectoryLock(const std::filesystem::path &directory,
                             std::chrono::steady_clock::time_point deadline)
    : handle_(0) {
    std::error_code error;
    const auto canonical = std::filesystem::canonical(std::filesystem::absolute(directory), error);

    if (error || !std::filesystem::is_directory(canonical, error) || error) {
        status_ = Status::unavailable;

        return;
    }

    // One name per directory however a caller spells it: NTFS compares names without case.
    auto name = canonical.lexically_normal().make_preferred().wstring();
    const auto folded_size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, name.data(),
                                           static_cast<int>(name.size()), nullptr, 0, nullptr,
                                           nullptr, 0);
    std::wstring folded(folded_size > 0 ? static_cast<std::size_t>(folded_size) : 0, L'\0');
    CurrentUser user;

    if (folded_size <= 0 ||
        !LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, name.data(),
                       static_cast<int>(name.size()), folded.data(), folded_size, nullptr, nullptr,
                       0) ||
        user.read() != CurrentUser::Reading::read || !IsValidSid(user.sid())) {
        return;
    }

    // The user is part of the name: the Local namespace is shared by the users of a session.
    Sha256 hash;
    hash.update(folded.data(), folded.size() * sizeof(wchar_t));
    hash.update(user.sid(), GetLengthSid(user.sid()));
    const auto digest = hash.finish();

    for (std::size_t index = 0; index < 8; ++index) {
        device_ = device_ << 8 | digest[index];
        inode_ = inode_ << 8 | digest[8 + index];
    }

    if (!enter_queue(deadline)) {
        status_ = Status::timeout;
        leave_queue();

        return;
    }

    const auto hex = hex_digest(digest);
    const auto mutex = CreateMutexW(
            nullptr, FALSE,
            (L"Local\\Voyemu.StateDirectory." + std::wstring(hex.begin(), hex.end())).c_str());

    if (!mutex) {
        leave_queue();

        return;
    }

    handle_ = reinterpret_cast<std::intptr_t>(mutex);
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
    const auto result = WaitForSingleObject(mutex, static_cast<DWORD>(std::clamp<std::int64_t>(
                                                           remaining.count(), 0, INFINITE - 1)));

    // A holder that exited without releasing the mutex abandoned it, as an exiting POSIX holder
    // releases its flock.
    if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) {
        status_ = Status::held;

        return;
    }

    status_ = result == WAIT_TIMEOUT ? Status::timeout : Status::failed;
    leave_queue();
}

void DirectoryLock::release_handle() {
    if (handle_) {
        if (status_ == Status::held) {
            ReleaseMutex(reinterpret_cast<HANDLE>(handle_));
        }

        CloseHandle(reinterpret_cast<HANDLE>(handle_));
        handle_ = 0;
    }
}

bool link_exclusive(const std::filesystem::path &existing, const std::filesystem::path &link) {
    return ::CreateHardLinkW(win32_file_path(link).c_str(), win32_file_path(existing).c_str(),
                             nullptr) != 0;
}

bool replace_file(const std::filesystem::path &from, const std::filesystem::path &to) {
    return ::MoveFileExW(win32_file_path(from).c_str(), win32_file_path(to).c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::error_code replace_mapped_file(const std::filesystem::path &from,
                                    const std::filesystem::path &to) {
    if (replace_file(from, to)) {
        return {};
    }

    // NTFS requires POSIX rename semantics to replace an open destination. Readers that still
    // map the old file keep their view until they reopen the new name.
    const auto destination = win32_file_path(std::filesystem::absolute(to).make_preferred());
    const auto name_bytes = destination.size() * sizeof(wchar_t);

    if (name_bytes > MAXDWORD - sizeof(FILE_RENAME_INFO)) {
        return {ERROR_FILENAME_EXCED_RANGE, std::system_category()};
    }

    FILE_RENAME_INFO rename{};
    rename.Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    rename.FileNameLength = static_cast<DWORD>(name_bytes);
    std::vector<std::byte> buffer(sizeof(rename) + name_bytes);
    constexpr auto name_offset = offsetof(FILE_RENAME_INFO, FileName);
    std::memcpy(buffer.data(), &rename, name_offset);
    std::memcpy(buffer.data() + name_offset, destination.data(), name_bytes);

    const HANDLE source = CreateFileW(win32_file_path(from).c_str(), DELETE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
                                      nullptr);

    if (source == INVALID_HANDLE_VALUE) {
        return {static_cast<int>(GetLastError()), std::system_category()};
    }

    const bool replaced = SetFileInformationByHandle(source, FileRenameInfoEx, buffer.data(),
                                                     static_cast<DWORD>(buffer.size())) != 0;
    const auto error = replaced ? ERROR_SUCCESS : GetLastError();
    CloseHandle(source);

    return {static_cast<int>(error), std::system_category()};
}

void resize_file(const std::filesystem::path &path, std::uint64_t bytes) {
    const auto file = ::CreateFileW(win32_file_path(path).c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        throw std::filesystem::filesystem_error(
                "resize_file", path,
                std::error_code(static_cast<int>(::GetLastError()), std::system_category()));
    }

    LARGE_INTEGER size{};
    LARGE_INTEGER end{};
    end.QuadPart = static_cast<LONGLONG>(bytes);
    DWORD returned = 0;

    // POSIX growth leaves a hole; a filesystem without sparse files allocates the extent instead.
    if (::GetFileSizeEx(file, &size) && size.QuadPart < end.QuadPart) {
        ::DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
    }

    const bool resized = ::SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && ::SetEndOfFile(file);
    const auto error = ::GetLastError();
    ::CloseHandle(file);

    if (!resized) {
        throw std::filesystem::filesystem_error(
                "resize_file", path,
                std::error_code(static_cast<int>(error), std::system_category()));
    }
}

bool reparse_point(const std::filesystem::path &path) {
    const auto attributes = ::GetFileAttributesW(win32_file_path(path).c_str());

    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool foreign_owner(const std::filesystem::path &) {
    return false;
}

bool error_terminal() {
    DWORD mode = 0;

    return GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode) != 0;
}
} // namespace voyemu::os

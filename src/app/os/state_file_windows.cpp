#include "os/current_user_windows.hpp"
#include "os/fs.hpp"
#include "os/private_state_security.hpp"
#include "os/state_file.hpp"

namespace voyemu::os {
namespace {
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;

    ~Handle() {
        if (value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }
};

// The owner of a state file or directory: the current user, or SYSTEM or Administrators, which own
// what an elevated member of Administrators creates and which other Windows owner checks of
// Voyemu trust beside the current user.
bool trusted_owner(HANDLE file) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;

    if (GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                        nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }

    CurrentUser user;
    TrustedAccounts accounts;
    const bool trusted = owner && IsValidSid(owner) && user.read() == CurrentUser::Reading::read &&
                         accounts.create() &&
                         (EqualSid(owner, user.sid()) || accounts.contains(owner));
    LocalFree(descriptor);

    return trusted;
}
} // namespace

bool create_private_directory_exclusive(const std::filesystem::path &path) {
    detail::PrivateStateSecurity security;

    return CreateDirectoryW(win32_file_path(path).c_str(), &security.attributes);
}

bool create_private_directory(const std::filesystem::path &path) {
    detail::PrivateStateSecurity security;

    return CreateDirectoryW(win32_file_path(path).c_str(), &security.attributes) ||
           GetLastError() == ERROR_ALREADY_EXISTS;
}

bool trusted_directory(const std::filesystem::path &path) {
    return restrict_private_directory(path) == PrivateDirectory::restricted;
}

PrivateDirectory restrict_private_directory(const std::filesystem::path &path) {
    const Handle directory{CreateFileW(
            win32_file_path(path).c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};

    // CreateDirectoryW gave a new directory its private DACL; Wine ignores a later change of the
    // DACL, so an existing directory keeps its own.
    BY_HANDLE_FILE_INFORMATION info{};

    return directory.value != INVALID_HANDLE_VALUE &&
                           GetFileInformationByHandle(directory.value, &info) &&
                           (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                           !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                           trusted_owner(directory.value)
                   ? PrivateDirectory::restricted
                   : PrivateDirectory::foreign;
}

StateRead read_state_file(const std::filesystem::path &path, std::size_t limit) {
    StateRead result;
    const Handle file{CreateFileW(win32_file_path(path).c_str(), GENERIC_READ | READ_CONTROL,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};

    if (file.value == INVALID_HANDLE_VALUE) {
        return result;
    }

    if (!GetFileInformationByHandle(file.value, &info)) {
        result.status = StateRead::Status::failed;
    } else if (GetFileType(file.value) != FILE_TYPE_DISK ||
               (info.dwFileAttributes &
                (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        result.status = StateRead::Status::irregular;
    } else if (info.nNumberOfLinks != 1) {
        result.status = StateRead::Status::linked;
    } else if (!trusted_owner(file.value)) {
        result.status = StateRead::Status::foreign;
    } else if (((std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow) > limit) {
        result.status = StateRead::Status::oversized;
    } else {
        char buffer[8192];

        for (;;) {
            DWORD count = 0;

            if (!ReadFile(file.value, buffer, sizeof buffer, &count, nullptr)) {
                result.status = StateRead::Status::failed;

                return result;
            }

            if (!count) {
                break;
            }

            if (count > limit - result.bytes.size()) {
                result.status = StateRead::Status::oversized;

                return result;
            }

            result.bytes.append(buffer, count);
        }

        result.status = StateRead::Status::read;
    }

    return result;
}

std::optional<StateStamp> state_stamp(const std::filesystem::path &path) {
    const Handle file{CreateFileW(win32_file_path(path).c_str(),
                                  FILE_READ_ATTRIBUTES | READ_CONTROL,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};

    if (file.value == INVALID_HANDLE_VALUE || GetFileType(file.value) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.value, &info) ||
        !GetFileInformationByHandleEx(file.value, FileBasicInfo, &basic, sizeof basic) ||
        info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes &
         (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY)) ||
        !trusted_owner(file.value)) {
        return std::nullopt;
    }

    return StateStamp{info.dwVolumeSerialNumber,
                      (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
                      (std::int64_t(info.ftCreationTime.dwHighDateTime) << 32) |
                              info.ftCreationTime.dwLowDateTime,
                      (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                      (std::int64_t(info.ftLastWriteTime.dwHighDateTime) << 32) |
                              info.ftLastWriteTime.dwLowDateTime,
                      basic.ChangeTime.QuadPart,
                      info.dwFileAttributes};
}

StateReplacement replace_state_file(const std::filesystem::path &from,
                                    const std::filesystem::path &to) {
    // MOVEFILE_WRITE_THROUGH returns after the move, the directory entry included, reached the
    // device.
    if (MoveFileExW(win32_file_path(from).c_str(), win32_file_path(to).c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return {StateReplacement::Status::replaced, 0};
    }

    const auto error = GetLastError();

    return {error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION
                    ? StateReplacement::Status::busy
                    : StateReplacement::Status::failed,
            error};
}
} // namespace voyemu::os

#pragma once
#include "os/fs.hpp"
#ifdef _WIN32
#include "os/private_state_security.hpp"
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace voyemu::os {
// Test only. Never adopt an existing directory. Keep the object open until cleanup so a
// removed directory's file index cannot be recycled for a replacement at the same path.
class ScratchRoot {
public:
    ScratchRoot() = default;
    ScratchRoot(const ScratchRoot &) = delete;
    ScratchRoot &operator=(const ScratchRoot &) = delete;

#ifdef _WIN32
    bool create(const std::filesystem::path &path) {
        detail::PrivateStateSecurity security;
        const auto name = win32_file_path(path);

        if (!CreateDirectoryW(name.c_str(), &security.attributes)) {
            return false;
        }

        handle_ = CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};

        if (handle_ == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return false;
        }

        identity_ = {info.dwVolumeSerialNumber,
                     (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow};

        return true;
    }

    ~ScratchRoot() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    bool create(const std::filesystem::path &path) {
        if (::mkdir(path.c_str(), 0700) != 0) {
            return false;
        }

        handle_ = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        struct stat info{};

        if (handle_ < 0 || ::fstat(handle_, &info) || info.st_uid != ::geteuid() ||
            (info.st_mode & 0777) != 0700) {
            return false;
        }

        identity_ = {std::uint64_t(info.st_dev), std::uint64_t(info.st_ino)};

        return true;
    }

    ~ScratchRoot() {
        if (handle_ >= 0) {
            ::close(handle_);
        }
    }

private:
    int handle_ = -1;
#endif
    FileObject identity_;

public:
    bool matches(const std::filesystem::path &path) const {
        return owned_file_object(path, true).object == identity_;
    }
};
} // namespace voyemu::os

#include "machine_lock.hpp"
#include "os/path_encoding.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace voyemu {
MachineFileLock::MachineFileLock(const std::filesystem::path &path, bool create) {
    if (!create &&
        std::filesystem::symlink_status(path).type() == std::filesystem::file_type::not_found) {
        return;
    }

    if (std::filesystem::is_directory(std::filesystem::symlink_status(path))) {
        throw VoyemuError("SESSION_LOCK",
                          "legacy publication lock directory retained at " + path_utf8(path));
    }

    const int file = ::open(path.c_str(), (create ? O_CREAT : 0) | O_RDWR | O_CLOEXEC | O_NOFOLLOW,
                            0600);

    if (file >= 0) {
        struct stat held{}, named{};
        struct flock lease{};
        lease.l_type = F_WRLCK;
        lease.l_whence = SEEK_SET;
        lease.l_len = 1;

        // Match the first-byte lock taken by LockFileEx under Wine.
        if (::fstat(file, &held) == 0 && S_ISREG(held.st_mode) && held.st_uid == ::geteuid() &&
            !(held.st_mode & 0077) && held.st_nlink == 1 && held.st_size == 0 &&
            ::fcntl(file, F_OFD_SETLK, &lease) == 0 && ::lstat(path.c_str(), &named) == 0 &&
            held.st_dev == named.st_dev && held.st_ino == named.st_ino) {
            handle_ = file;

            return;
        }

        ::close(file);
    }

    throw VoyemuError("SESSION_LOCK",
                      "cannot acquire private publication lock at " + path_utf8(path));
}

MachineFileLock::~MachineFileLock() {
    if (handle_ == -1) {
        return;
    }

    ::close(static_cast<int>(handle_));
}
} // namespace voyemu

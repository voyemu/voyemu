#include "machine_lock.hpp"
#include "os/current_user_windows.hpp"
#include "os/path_encoding.hpp"
#include "os/private_state_security.hpp"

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

    const auto file = detail::open_private_state_lock(
            path, GENERIC_READ | GENERIC_WRITE | READ_CONTROL, create ? OPEN_ALWAYS : OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT);

    if (file != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info{};

        if (GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            info.nNumberOfLinks == 1 && info.nFileSizeHigh == 0 && info.nFileSizeLow == 0 &&
            os::owned_by_current_user(file)) {
            handle_ = reinterpret_cast<std::intptr_t>(file);

            return;
        }

        CloseHandle(file);
    }

    throw VoyemuError("SESSION_LOCK",
                      "cannot acquire private publication lock at " + path_utf8(path));
}

MachineFileLock::~MachineFileLock() {
    if (handle_ == -1) {
        return;
    }

    CloseHandle(reinterpret_cast<HANDLE>(handle_));
}
} // namespace voyemu

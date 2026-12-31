#include "os/stat_time.hpp"
#include "os/state_file.hpp"
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace voyemu::os {
namespace {
struct Descriptor {
    int value = -1;

    ~Descriptor() {
        if (value >= 0) {
            ::close(value);
        }
    }
};
} // namespace

bool create_private_directory(const std::filesystem::path &path) {
    struct stat status{};

    // An existing ancestor may lie in a directory the user cannot write, where mkdir can fail
    // with EACCES before it reports EEXIST.
    return ::stat(path.c_str(), &status) == 0 || ::mkdir(path.c_str(), 0700) == 0 ||
           errno == EEXIST;
}

bool create_private_directory_exclusive(const std::filesystem::path &path) {
    return ::mkdir(path.c_str(), 0700) == 0;
}

bool trusted_directory(const std::filesystem::path &path) {
    struct stat status{};

    return !::lstat(path.c_str(), &status) && S_ISDIR(status.st_mode) &&
           status.st_uid == ::geteuid() && !(status.st_mode & 0022);
}

PrivateDirectory restrict_private_directory(const std::filesystem::path &path) {
    struct stat status{};

    if (::stat(path.c_str(), &status) != 0 || status.st_uid != ::geteuid()) {
        return PrivateDirectory::foreign;
    }

    return ::chmod(path.c_str(), 0700) == 0 ? PrivateDirectory::restricted
                                            : PrivateDirectory::permissions_failed;
}

StateRead read_state_file(const std::filesystem::path &path, std::size_t limit) {
    StateRead result;
    // O_NONBLOCK keeps a FIFO in place of the file from blocking the open.
    const Descriptor file{::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat info{};

    if (file.value < 0) {
        result.status = errno == ELOOP ? StateRead::Status::irregular : StateRead::Status::absent;

        return result;
    }

    if (::fstat(file.value, &info) != 0) {
        result.status = StateRead::Status::failed;
    } else if (!S_ISREG(info.st_mode)) {
        result.status = StateRead::Status::irregular;
    } else if (info.st_nlink != 1) {
        result.status = StateRead::Status::linked;
    } else if (info.st_uid != ::geteuid()) {
        result.status = StateRead::Status::foreign;
    } else if (static_cast<std::uint64_t>(info.st_size) > limit) {
        result.status = StateRead::Status::oversized;
    } else {
        char buffer[8192];

        for (;;) {
            const auto count = ::read(file.value, buffer, sizeof buffer);

            if (count < 0 && errno == EINTR) {
                continue;
            }

            if (count < 0) {
                result.status = StateRead::Status::failed;

                return result;
            }

            if (count == 0) {
                break;
            }

            if (static_cast<std::size_t>(count) > limit - result.bytes.size()) {
                result.status = StateRead::Status::oversized;

                return result;
            }

            result.bytes.append(buffer, static_cast<std::size_t>(count));
        }

        result.status = StateRead::Status::read;
    }

    return result;
}

std::optional<StateStamp> state_stamp(const std::filesystem::path &path) {
    struct stat info{};

    if (::lstat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1 ||
        info.st_uid != ::geteuid()) {
        return std::nullopt;
    }

    const auto modified = modified_time(info), changed = changed_time(info);

    // POSIX keeps no creation time; the inode number of a removed file can be reused, which the
    // change time of the new incarnation still tells apart.
    return StateStamp{static_cast<std::uint64_t>(info.st_dev),
                      static_cast<std::uint64_t>(info.st_ino),
                      0,
                      static_cast<std::uint64_t>(info.st_size),
                      static_cast<std::int64_t>(modified.tv_sec) * 1000000000 + modified.tv_nsec,
                      static_cast<std::int64_t>(changed.tv_sec) * 1000000000 + changed.tv_nsec,
                      static_cast<std::uint32_t>(info.st_mode)};
}

StateReplacement replace_state_file(const std::filesystem::path &from,
                                    const std::filesystem::path &to) {
    if (::rename(from.c_str(), to.c_str()) != 0) {
        return {StateReplacement::Status::failed, static_cast<unsigned long>(errno)};
    }

    const auto parent = to.parent_path().empty() ? std::filesystem::path(".") : to.parent_path();
    const Descriptor directory{::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};

    // The new name is already visible, so a failed directory flush cannot undo it; the next
    // publication flushes the directory again.
    if (directory.value >= 0) {
        (void)::fsync(directory.value);
    }

    return {StateReplacement::Status::replaced, 0};
}
} // namespace voyemu::os

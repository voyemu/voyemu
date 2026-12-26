#include "main_host.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
void check(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Creates a file and binds a unix socket as QEMU does for its console file and QMP endpoint.
void create(const std::filesystem::path &directory) {
    const auto file = directory / "console.log";
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);

    check(fd >= 0, "console file not created");
    ::close(fd);
    const auto socket_path = directory / "qmp.sock";
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    check(socket_path.string().size() < sizeof(address.sun_path), "socket path too long");
    std::strcpy(address.sun_path, socket_path.c_str());
    const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
    check(listener >= 0 &&
                  ::bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0,
          "socket not bound");
    ::close(listener);
}

bool owner_writable_only(const std::filesystem::path &path) {
    struct stat info{};

    return ::lstat(path.c_str(), &info) == 0 && (info.st_mode & (S_IWGRP | S_IWOTH)) == 0 &&
           (info.st_mode & S_IWUSR) != 0;
}
} // namespace

// Link the real POSIX entry point to this probe instead of starting a supervisor.
int voyemu::cli::dispatch(int argc, char **argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--create") {
            create(argv[2]);

            return 0;
        }

        check(argc == 2, "temporary root required");
        // CTest on macOS sets a TMPDIR too long for a socket path within sun_path; the system
        // /tmp keeps it short there, and the temporary directory of the system does elsewhere.
        const auto temp = voyemu::os::platform_name == "macOS"
                                  ? std::filesystem::path("/tmp")
                                  : std::filesystem::temp_directory_path();
        const auto root = std::filesystem::canonical(temp) /
                          ("voyemu-main-host-" + std::to_string(::getpid()));
        std::filesystem::remove_all(root);
        std::filesystem::create_directory(root);
        std::filesystem::permissions(root, std::filesystem::perms::owner_all);
        // The umask of a user private group; the launcher removes the group write bit.
        ::umask(0002);
        const auto plain = root / "plain";
        std::filesystem::create_directory(plain);
        create(plain);
        check(!owner_writable_only(plain / "qmp.sock"),
              "the group umask makes a QMP socket group-writable");
        voyemu::cli::restrict_file_modes();
        const mode_t restricted = ::umask(0);
        ::umask(restricted);
        check(restricted == (S_IWGRP | S_IWOTH), "umask keeps only the bits of the user");
        const auto own = root / "own";
        std::filesystem::create_directory(own);
        create(own);
        check(owner_writable_only(own / "console.log") && owner_writable_only(own / "qmp.sock"),
              "files of the launcher stay writable only by their owner");
        // A child such as QEMU inherits the restricted umask.
        const auto child_directory = root / "child";
        std::filesystem::create_directory(child_directory);
        voyemu::ProcessSpec spec;
        spec.executable = std::filesystem::canonical(argv[0]);
        spec.arguments = {"--create", child_directory.string()};
        spec.output = root / "child.log";
        auto child = voyemu::ChildProcess::launch(spec);

        while (child.alive()) {
            ::usleep(10000);
        }

        check(child.exit_code() == 0, "child failed");
        check(owner_writable_only(child_directory / "console.log") &&
                      owner_writable_only(child_directory / "qmp.sock"),
              "files of a child stay writable only by their owner");
        // A stricter umask stays as it is.
        ::umask(0077);
        voyemu::cli::restrict_file_modes();
        const mode_t strict = ::umask(0);
        check(strict == 0077, "a stricter umask is kept");
        std::filesystem::remove_all(root);
        std::cout << "launcher file modes stay owner-writable under a group umask\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

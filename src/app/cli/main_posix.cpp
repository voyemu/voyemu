#include "core/process.hpp"
#include "main_host.hpp"
#include <csignal>
#include <sys/stat.h>

int main(int argc, char **argv) {
    if (auto result = voyemu::ChildProcess::run_child_owner(argc, argv)) {
        return *result;
    }

    return voyemu::cli::dispatch(argc, argv);
}

namespace voyemu::cli {
std::optional<int> host_command(int, char **) {
    return std::nullopt;
}

void ignore_broken_pipe() {
    std::signal(SIGPIPE, SIG_IGN);
}

void restrict_file_modes() {
    // A user private group gives umask 0002; group and others never get write access.
    ::umask(::umask(0) | S_IWGRP | S_IWOTH);
}
} // namespace voyemu::cli

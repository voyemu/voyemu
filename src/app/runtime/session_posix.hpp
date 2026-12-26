#pragma once
#include "session_internal.hpp"
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

// Unix-domain socket helpers of the macOS and Linux parts of Session.
namespace voyemu::session_detail {
struct Fd {
    int value = -1;

    explicit Fd(int fd) : value(fd) {}

    ~Fd() {
        if (value >= 0) {
            ::close(value);
        }
    }
};

void wait_fd(int fd, short events, const ControlTimeout &timeout, ControlPhase phase,
             decltype(&::poll) poll_wait = ::poll);
int unix_connect(const std::filesystem::path &endpoint, int timeout, bool owned);
// The QMP stream over a connected Unix-domain socket, which it then owns.
std::unique_ptr<QmpStream> qmp_stream(int fd);
} // namespace voyemu::session_detail

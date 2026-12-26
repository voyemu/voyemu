#include "error.hpp"
#include "session_posix.hpp"
#include <cassert>
using namespace voyemu;
using namespace voyemu::session_detail;
using namespace std::chrono_literals;

namespace {
// A static storage initializer may throw only inside a function, as session_control.test.cpp does.
ClusterDeadline &current() {
    static ClusterDeadline time{1s};

    return time;
}

std::vector<int> waits;

int interrupted(pollfd *, nfds_t, int milliseconds) {
    waits.push_back(milliseconds);
    assert(waits.size() <= 3);
    current() += 1200us;
    errno = EINTR;

    return -1;
}

int ready(pollfd *item, nfds_t, int milliseconds) {
    assert(milliseconds == 1);
    current() += 100us;
    item->revents = POLLIN | POLLERR;

    return 1;
}
} // namespace

int main() {
    const auto clock = [] {
        return current();
    };
    const ControlTimeout timeout{false, current() + 3ms, clock};

    try {
        wait_fd(-1, POLLIN, timeout, ControlPhase::sent, interrupted);
        assert(false);
    } catch (const VoyemuError &error) {
        assert(error.code() == "IPC_TIMEOUT_UNKNOWN");
    }

    assert((waits == std::vector<int>{3, 2, 1}));

    // A queued reply can accompany POLLERR. Readiness at the deadline is too late, though.
    const ControlTimeout last{false, current() + 200us, clock};
    wait_fd(-1, POLLIN, last, ControlPhase::sent, ready);
    try {
        wait_fd(-1, POLLIN, last, ControlPhase::before_send, ready);
        assert(false);
    } catch (const VoyemuError &error) {
        assert(error.code() == "IPC_CONNECT");
    }
}

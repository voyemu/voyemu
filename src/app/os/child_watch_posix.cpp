#include "os/child_owner_posix.hpp"
#include "os/child_watch.hpp"
#include "os/process.hpp"
#include <unistd.h>

namespace voyemu::os {
ChildWatch::~ChildWatch() = default;

ChildWatch::Opening ChildWatch::open(std::uint64_t pid) {
    if (pid == 0 || pid > 0x7fffffffULL) {
        return Opening::invalid;
    }

    if (!process_exists(static_cast<std::int64_t>(pid))) {
        return Opening::unavailable;
    }

    const auto owner = parent_process(pid);

    if (pid != static_cast<std::uint64_t>(::getpid()) && owner != ::getpid()) {
        if (!owner || !owned_session_child(*owner, pid)) {
            return Opening::foreign;
        }

        handle_ = -*owner;
    } else {
        handle_ = static_cast<std::intptr_t>(pid);
    }

    pid_ = pid;

    return Opening::opened;
}

bool ChildWatch::alive() const {
    if (handle_ < 0) {
        return owned_session_child(-handle_, pid_) && process_exists(pid_);
    }

    return handle_ && process_exists(static_cast<std::int64_t>(handle_));
}
} // namespace voyemu::os

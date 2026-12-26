#pragma once
#include "model.hpp"
#include <chrono>
#include <string_view>

namespace voyemu::session_detail {
// A status carries the vehicle state and the field catalogue of the machine, up to the 1598 fields
// of Passion.
inline constexpr std::size_t maximum_message = 1024 * 1024;
using ClusterDeadline = std::chrono::steady_clock::time_point;
enum class ControlPhase {
    before_send,
    sent
};
enum class ControlReply {
    early_busy,
    receipt
};

// Only waits take rounded milliseconds. Never turn them back into a new deadline.
struct ControlTimeout {
    bool cluster;
    ClusterDeadline deadline;
    ClusterDeadline (*now)() = std::chrono::steady_clock::now;

    static ControlTimeout after(int milliseconds) {
        return {false, std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds)};
    }

    [[noreturn]] void timed_out(ControlPhase phase) const;
    int remaining(ControlPhase phase = ControlPhase::sent) const;
    Json parse(const std::string &bytes) const;

    // A zero-byte nonblocking write can retry, but cannot renew the budget. Once bytes have
    // been sent, expiry must never be reported as a connection failure.
    void write_all(std::string_view bytes, ControlPhase phase, auto &&write) const {
        while (!bytes.empty()) {
            (void)remaining(phase);
            const auto count = write(bytes, phase);

            if (count != 0) {
                phase = ControlPhase::sent;
                bytes.remove_prefix(count);
            }
        }

        (void)remaining(phase);
    }

    Json exchange(std::string_view text, std::size_t limit, ControlReply reply, auto write,
                  auto read) const {
        try {
            write_all(text, ControlPhase::before_send, write);
        } catch (...) {
            // A socket can close before consuming the request. Accept only the exact admission
            // rejection, within the same deadline; never replay a failed write.
            if (reply == ControlReply::early_busy && now() < deadline) {
                try {
                    const auto response = parse(read(maximum_message));

                    if (response ==
                        Json{{"ok", false}, {"error", "IPC_BUSY: active connection limit"}}) {
                        return response;
                    }
                } catch (...) { /* Ignored: preserve the original write failure. */
                }
            }

            throw;
        }

        auto response = parse(read(limit));

        if (reply == ControlReply::receipt) {
            write_all("received\n", ControlPhase::sent, write);
        }

        return response;
    }
};
} // namespace voyemu::session_detail

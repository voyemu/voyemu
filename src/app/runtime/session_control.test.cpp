#include "session_control.hpp"
#include "error.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
using namespace voyemu;
using namespace voyemu::session_detail;
using namespace std::chrono_literals;

namespace {
ClusterDeadline &current() {
    static ClusterDeadline time{1s};

    return time;
}

ClusterDeadline clock_now() {
    return current();
}

void expect_error(std::string_view code, auto action) {
    try {
        action();
    } catch (const VoyemuError &error) {
        assert(error.code() == code);

        return;
    }

    assert(false);
}

void deadline_and_parse() {
    const ControlTimeout expired{false, current() - 1ms, clock_now};

    expect_error("IPC_TIMEOUT_UNKNOWN", [&] {
        expired.parse("{}");
    });
    expect_error("IPC_TIMEOUT_UNKNOWN", [&] {
        expired.parse("not JSON");
    });
    expect_error("IPC_CONNECT", [&] {
        expired.remaining(ControlPhase::before_send);
    });
    const ControlTimeout long_request{false, current() + 180s, clock_now};
    assert(long_request.remaining() == 180000);
    const ControlTimeout cluster_expired{true, current() - 1ms, clock_now};
    expect_error("CLUSTER_UI_RESOURCE_LIMIT", [&] {
        cluster_expired.remaining(ControlPhase::before_send);
    });

    for (bool cluster : {false, true}) {
        const auto code = cluster ? "CLUSTER_UI_RESOURCE_LIMIT" : "IPC_TIMEOUT_UNKNOWN";
        const auto ticking = [] {
            const auto before = current();
            current() += 1us;

            return before;
        };

        for (const auto bytes : {"{}", "not JSON"}) {
            const ControlTimeout parsing{cluster, current() + 1us, ticking};
            // The first check has time left; the result is late only after parsing.
            expect_error(code, [&] {
                parsing.parse(bytes);
            });
            expect_error(code, [&] {
                parsing.remaining();
            });
        }
    }
}

void request_and_receipt() {
    const ControlTimeout timeout{false, current() + 5ms, clock_now};

    current() += 2ms; // Connection time is already spent.
    std::string written;
    auto write = [&](std::string_view bytes, ControlPhase phase) {
        assert((phase == ControlPhase::before_send) == written.empty());

        if (written.empty()) {
            assert(timeout.remaining(phase) == 3);
            current() += 1200us;
            written += bytes.front();

            return std::size_t{1};
        }

        if (bytes == "received\n") {
            assert(timeout.remaining(phase) == 1);
            current() += 100us;
        } else {
            assert(timeout.remaining(phase) == 2);
            current() += 800us;
        }

        written += bytes;

        return bytes.size();
    };
    auto read = [&](std::size_t limit) {
        assert(limit == 4096 && written == "{}\n" && timeout.remaining() == 1);
        current() += 750us;

        return R"({"ok":true})";
    };
    const auto response = timeout.exchange("{}\n", 4096, ControlReply::receipt, write, read);
    assert(response.at("ok") && written == "{}\nreceived\n");
}

void expired_steps() {
    for (const auto step : {"connect", "blocked", "partial", "request", "read", "receipt"}) {
        const std::string_view stop(step);
        const ControlTimeout timeout{false, current() + 1ms, clock_now};

        if (stop == "connect") {
            current() += 1ms;
        }

        int writes = 0, reads = 0;
        auto write = [&](std::string_view bytes, ControlPhase) -> std::size_t {
            ++writes;

            if (stop == "blocked" || stop == "partial") {
                current() += 1ms;

                return stop == "blocked" ? 0 : 1;
            }

            if (stop == "request" || bytes == "received\n") {
                current() += 1ms;
            }

            return bytes.size();
        };
        auto read = [&](std::size_t) {
            ++reads;

            if (stop == "read") {
                current() += 1ms;
            }

            return "{}";
        };
        const bool unsent = stop == "connect" || stop == "blocked";
        expect_error(unsent ? "IPC_CONNECT" : "IPC_TIMEOUT_UNKNOWN", [&] {
            timeout.exchange("{}\n", 128, ControlReply::receipt, write, read);
        });
        assert(writes == (stop == "connect" ? 0 : stop == "receipt" ? 2 : 1));
        assert(reads == (stop == "read" || stop == "receipt" ? 1 : 0));
    }
}

void early_busy() {
    const Json busy{{"ok", false}, {"error", "IPC_BUSY: active connection limit"}};
    const ControlTimeout timeout{false, current() + 1ms, clock_now};
    auto exchange = [&](const std::string &reply, auto elapsed) {
        int attempts = 0;

        return timeout.exchange(
                "{}\n", 4096, ControlReply::early_busy,
                [&](std::string_view, ControlPhase) -> std::size_t {
                    ++attempts;
                    assert(attempts == 1);
                    throw VoyemuError("IPC_WRITE_UNKNOWN", "fixture");
                },
                [&](std::size_t limit) {
                    assert(limit == maximum_message);
                    current() += elapsed;

                    return reply;
                });
    };

    assert(exchange(busy.dump(), 100us) == busy);
    expect_error("IPC_WRITE_UNKNOWN", [&] {
        exchange(R"({"ok":true})", 0us);
    });
    expect_error("IPC_WRITE_UNKNOWN", [&] {
        exchange("broken", 0us);
    });
    expect_error("IPC_WRITE_UNKNOWN", [&] {
        exchange(busy.dump(), 900us);
    });
}
} // namespace

int main() try {
    deadline_and_parse();
    request_and_receipt();
    expired_steps();
    early_busy();

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

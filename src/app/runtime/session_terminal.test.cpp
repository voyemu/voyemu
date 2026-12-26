#include "session_terminal.hpp"
#include <cassert>
#include <exception>
#include <iostream>

using namespace voyemu;

int main() try {
    const Json record{{"session_id", "epoch"}, {"endpoint", "owned"}};
    auto terminal = record;

    terminal["stopped"] = true;
    terminal["deliveries"] = {{"qnx", {{"status", "not_started"}}}};
    assert(terminal_epoch(terminal, record) && session_cleanup_complete(terminal));

    for (const auto *changed : {"none", "session_id", "endpoint", "active", "busy"}) {
        const std::string change = changed;
        auto active = record;
        auto runtime = terminal;
        runtime["stopped"] = false;
        int reads = 0, sends = 0;
        const auto read = [&](bool late) -> std::optional<Json> {
            ++reads;
            assert(late == (sends == 1));

            if (terminal_epoch(runtime, record) && active == record) {
                return runtime;
            }

            return std::nullopt;
        };
        const auto send = [&]() -> Json {
            ++sends;
            runtime["stopped"] = true;

            if (change == "active") {
                active["endpoint"] = "replacement";
            } else if (change != "none") {
                runtime[change] = "replacement";
            }

            throw VoyemuError(change == "busy" ? "IPC_BUSY" : "IPC_READ_UNKNOWN", "fixture");
        };

        try {
            const auto result = session_status(read, send);
            assert(change == "none" && result == terminal);
        } catch (const VoyemuError &) {
            assert(change != "none");
        }

        assert(sends == 1 && reads == (change == "busy" ? 1 : 2));
    }

    auto &cleanup = terminal["deliveries"]["qnx"]["cleanup"];
    cleanup = {{"status", "retained_for_failed_cleanup"}, {"ram_removed", false}};
    assert(!session_cleanup_complete(terminal));
    cleanup = {{"status", "ram_not_created"}, {"processed", true}, {"ram_removed", false}};
    assert(session_cleanup_complete(terminal));
    cleanup["status"] = "removed_after_handoff";
    assert(!session_cleanup_complete(terminal));
    cleanup["ram_removed"] = true;
    assert(session_cleanup_complete(terminal));

    auto &shutdown = terminal["deliveries"]["android"]["shutdown"];
    shutdown = {{"wrapper_terminal", true}, {"ports_released", true}};
    assert(session_detail::android_release_recorded(terminal));
    shutdown = {{"mode", "host_only"}, {"wrapper_terminal", true}, {"foreign_listeners", true}};
    assert(session_detail::android_release_recorded(terminal));
    shutdown.erase("foreign_listeners");
    assert(!session_detail::android_release_recorded(terminal));
    terminal["host_recovery"] = {{"session_id", "epoch"},
                                 {"sdk", {{"terminal", true}, {"ports_released", true}}}};
    assert(session_detail::android_release_recorded(terminal));
    terminal["host_recovery"]["session_id"] = "other";
    assert(!session_detail::android_release_recorded(terminal));

    for (const int free_at : {0, 2, 4}) {
        int tick = 0;
        try {
            session_detail::await_release(
                    [&] {
                        return tick >= free_at;
                    },
                    [&] {
                        return ++tick < 4;
                    });
            assert(tick == free_at && tick < 4);
        } catch (const VoyemuError &error) {
            assert(error.code() == "SESSION_STOP_RESOURCES_UNKNOWN" && tick == 4 && free_at == 4);
        }
    }
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

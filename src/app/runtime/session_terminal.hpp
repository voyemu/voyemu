#pragma once
#include "model.hpp"

namespace voyemu {
inline bool terminal_epoch(const Json &terminal, const Json &record) {
    return terminal.value("stopped", false) &&
           terminal.at("session_id") == record.at("session_id") &&
           terminal.at("endpoint") == record.at("endpoint") && record.at("endpoint").is_string() &&
           record.at("endpoint") != "";
}

inline bool session_cleanup_complete(const Json &terminal) {
    const auto qnx = terminal.at("deliveries").value("qnx", Json::object());

    if (!qnx.contains("cleanup")) {
        const auto status = qnx.value("status", std::string{});

        return (qnx.empty() || status == "not_started" || status == "stopped" || status == "off") &&
               terminal.value("qnx_pid", 0LL) <= 1 && qnx.value("pid", 0LL) <= 1;
    }

    const auto &cleanup = qnx.at("cleanup");
    const auto status = cleanup.value("status", std::string{});

    return cleanup.value("processed", false) &&
           ((status == "removed_after_handoff" && cleanup.value("ram_removed", false)) ||
            (status == "ram_not_created" && !cleanup.value("ram_removed", true)));
}

inline bool session_ipc_interrupted(std::string_view message) {
    const auto code = message.substr(0, message.find(':'));

    return code == "IPC_CONNECT" || code == "IPC_READ_UNKNOWN" || code == "IPC_WRITE_UNKNOWN" ||
           code == "IPC_TIMEOUT_UNKNOWN";
}

// A late terminal publication can answer a read, never authorize replay of a command.
template <class Read, class Send> Json session_status(Read read, Send send) {
    if (auto terminal = read(false)) {
        return *terminal;
    }

    try {
        return send();
    } catch (const std::exception &failure) {
        if (session_ipc_interrupted(failure.what())) {
            if (auto terminal = read(true)) {
                return *terminal;
            }
        }

        throw;
    }
}

namespace session_detail {
// A port number ceases to identify this session once its release has been recorded.
inline bool android_release_recorded(const Json &runtime) {
    if (!runtime.value("stopped", false)) {
        return false;
    }

    const auto shutdown = runtime.at("deliveries")
                                  .value("android", Json::object())
                                  .value("shutdown", Json::object());

    if (!shutdown.value("wrapper_terminal", false)) {
        return false;
    }

    if (shutdown.value("ports_released", false) ||
        (shutdown.value("mode", std::string{}) == "host_only" &&
         shutdown.value("foreign_listeners", false))) {
        return true;
    }

    const auto recovery = runtime.value("host_recovery", Json::object());
    const auto sdk = recovery.value("sdk", Json::object());

    return recovery.value("session_id", Json()) == runtime.at("session_id") &&
           sdk.value("terminal", false) && sdk.value("ports_released", false);
}

template <class Released, class Retry> void await_release(Released released, Retry retry) {
    while (!released()) {
        if (!retry()) {
            throw VoyemuError("SESSION_STOP_RESOURCES_UNKNOWN",
                              "session cwd, Android log or QNX RAM remains held or uninspectable");
        }
    }
}
} // namespace session_detail
} // namespace voyemu

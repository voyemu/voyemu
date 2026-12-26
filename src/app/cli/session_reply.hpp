#pragma once
#include "session.hpp"

namespace voyemu::cli {
inline Json session_reply(Session &session, const Json &operation,
                          const std::filesystem::path &selection) {
    auto result = session.handle(operation);

    if (selection.empty()) {
        return result;
    }

    try {
        const auto selected = read_private_json(selection);
        result.update({{"machine", selected.at("machine")},
                       {"machine_seed", selected.at("seed")},
                       {"machine_manifest_sha256", selected.at("manifest_sha256")}});
    } catch (const std::exception &) {
        if (!result.value("ok", false)) {
            return result;
        }

        // Dispatch succeeded. Do not let the transport replace its epoch with an unbound error.
        return {{"ok", false},
                {"session_id", result.at("session_id")},
                {"request_id", result.at("request_id")},
                {"error", "IPC_BINDING_UNKNOWN: machine binding unavailable after dispatch"}};
    }

    return result;
}
} // namespace voyemu::cli

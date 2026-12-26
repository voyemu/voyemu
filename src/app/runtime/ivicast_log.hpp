#pragma once
#include "ivicast.hpp"
#include "logging.hpp"
#include <cstdlib>

namespace voyemu {
// The file journal keeps debug records even without a verbose console.
inline CastTrace::Sink cast_debug_sink() {
    const char *level = std::getenv("VOYEMU_LOG_LEVEL");

    if (!level || (std::string_view(level) != "debug" && std::string_view(level) != "DEBUG")) {
        return nullptr;
    }

    return [](std::uint64_t request, std::string_view stage, std::string_view state) noexcept {
        try {
            logging::try_write(logging::Level::debug, "navigation", "ivicast.transition",
                               {{"request", request}, {"stage", stage}, {"state", state}});
        } catch (...) {
            // The single-field overload also protects field construction.
            logging::try_write(logging::Level::debug, "navigation", "ivicast.trace_failed", "stage",
                               "fields");
        }
    };
}

// Debug-only result of one pull/enter attempt; never decides admission.
std::string_view navigation_pull_result_state(std::string_view reason, bool revoked);
void navigation_pull_result(CastTrace &trace, std::uint64_t request, std::string_view reason,
                            bool revoked);
} // namespace voyemu

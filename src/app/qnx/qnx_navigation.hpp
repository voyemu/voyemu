#pragma once
#include "error.hpp"
#include <map>
#include <nlohmann/json.hpp>
#include <regex>
#include <sstream>

namespace voyemu {
// The single OEM fact that both preparation sides gate the cluster navigation video input on:
// the generated adapter registry is built from the same adapter member of profile-qnx.json
// (qnx_adapter_registry.cmake reads it at configure time), and the Android preparation reads it
// through this function at run time. A fact outside the adapter block never half-enables it.
inline bool qnx_hmi_navigation(const nlohmann::json &profile_qnx) {
    const auto adapter = profile_qnx.find("adapter");

    if (adapter == profile_qnx.end() || !adapter->is_object()) {
        return false;
    }

    const auto fact = adapter->find("hmi_navigation");

    if (fact == adapter->end()) {
        return false;
    }

    if (!fact->is_boolean()) {
        throw VoyemuError("QNX_NAV_FACT", "adapter hmi_navigation needs a boolean");
    }

    return fact->get<bool>();
}

// A video input, not a rectangle for drawing a map in the cluster. The only
// supported mode is a whole, unrotated, opaque input at the origin. Both
// guests must use the very same slot from this release's pinned system image.
inline std::string navigation_video_input(std::string_view config) {
    std::istringstream lines{std::string(config)};
    std::string result;
    std::map<std::string, std::string> fields;
    bool surface = false;
    auto finish = [&] {
        if (!surface || fields["name"] != "SURFACE_CLUSTER_NAV") {
            return;
        }

        std::smatch match;

        if (!result.empty() || fields["id"] != "0x10201000" || fields["opacity"] != "1.0" ||
            fields["visibility"] != "0" ||
            !std::regex_match(fields["position"], match,
                              std::regex("0,0,([1-9][0-9]{0,3}),([1-9][0-9]{0,3})")) ||
            std::stoi(match[1]) > 1920 || std::stoi(match[2]) > 720) {
            throw VoyemuError("QNX_NAV_INPUT", "unsupported NAV surface");
        }

        result = match[1].str() + "x" + match[2].str();
    };

    for (std::string line; std::getline(lines, line);) {
        line.resize(std::min(line.size(), line.find('#')));
        std::erase_if(line, [](char c) {
            return c == ' ' || c == '\t' || c == '\r';
        });

        if (line.starts_with('[')) {
            finish();
            surface = line == "[surface]";
            fields.clear();
        } else if (surface && !line.empty()) {
            auto at = line.find('=');

            if (at == line.npos ||
                !fields.emplace(line.substr(0, at), line.substr(at + 1)).second) {
                throw VoyemuError("QNX_NAV_INPUT", "ambiguous surface property");
            }
        }
    }

    finish();

    if (result.empty()) {
        throw VoyemuError("QNX_NAV_INPUT", "NAV surface missing");
    }

    return result;
}

// The HMI console keeps its OEM redirect. Only the one page announcement
// goes to the session UART, never a callback or frame.
inline void navigation_observer(std::string &runtime) {
    constexpr std::string_view hmi = "LD_PRELOAD=/proc/boot/bin/qditest /usr/bin/hmimgr";
    const auto at = runtime.find(hmi);

    if (at == runtime.npos || at != runtime.rfind(hmi)) {
        throw VoyemuError("QNX_NAV_HMIG_ENTRY", "ambiguous HMIG owner");
    }

    runtime.insert(at + hmi.size(), " 3>&2 ");
    runtime.insert(at, "QGFX_IVICAST=1 ");
}

// Only adapters with a separate Screen input need a guest window. The shared
// WFD display consumes already bound planes, never a SURFACE_CLUSTER_NAV copy.
inline void navigation_runtime(std::string &runtime, const std::string &input) {
    constexpr std::string_view start = "qm_export_screen() {\n";
    const auto pos = runtime.find(start);

    if (pos == runtime.npos || pos != runtime.rfind(start)) {
        throw VoyemuError("QNX_NAV_EXPORT_ENTRY", "ambiguous Screen exporter");
    }

    runtime.insert(pos + start.size(), "    export QGFX_NAV_INPUT=" + input + "\n");
    navigation_observer(runtime);
}
} // namespace voyemu

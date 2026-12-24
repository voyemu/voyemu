#pragma once
#include "error.hpp"
#include <map>
#include <regex>
#include <sstream>

namespace voyemu {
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
inline void navigation_runtime(std::string &runtime, const std::string &input) {
    constexpr std::string_view start = "qm_export_screen() {\n";
    constexpr std::string_view hmi = "LD_PRELOAD=/proc/boot/bin/qditest /usr/bin/hmimgr";
    const auto pos = runtime.find(start);

    if (pos == runtime.npos || pos != runtime.rfind(start)) {
        throw VoyemuError("QNX_NAV_EXPORT_ENTRY", "ambiguous Screen exporter");
    }

    runtime.insert(pos + start.size(), "    export QGFX_NAV_INPUT=" + input + "\n");
    const auto at = runtime.find(hmi);

    if (at == runtime.npos || at != runtime.rfind(hmi)) {
        throw VoyemuError("QNX_NAV_HMIG_ENTRY", "ambiguous HMIG owner");
    }

    runtime.insert(at + hmi.size(), " 3>&2 ");
    runtime.insert(at, "QGFX_IVICAST=1 ");
}
} // namespace voyemu

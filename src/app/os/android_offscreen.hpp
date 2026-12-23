#pragma once
#include "os/platform.hpp"
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>

namespace voyemu::os {
// A hidden SDK still uses GLX for host rendering. The SDL child needs its own video driver.
// Keep these choices local to each child, including on later Android starts.
inline bool android_offscreen_host() {
    if (platform_name != "Linux") {
        return false;
    }

    for (const auto *name : {"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"}) {
        if (const auto *value = std::getenv(name); value && *value) {
            return false;
        }
    }

    return true;
}

inline std::map<std::string, std::string> android_offscreen_environment(std::string_view gpu) {
    std::map<std::string, std::string> env;

    if (android_offscreen_host()) {
        if (gpu == "host") {
            env = {{"ANDROID_EGL_ON_EGL", "1"},
                   {"ANGLE_DEFAULT_PLATFORM", "vulkan"},
                   {"EGL_PLATFORM", "surfaceless"}};
        }

        // Audio and some screen geometries select the full engine with a hidden Qt window.
        env.emplace("QT_QPA_PLATFORM", "offscreen");
        std::erase_if(env, [](const auto &item) {
            return std::getenv(item.first.c_str()) != nullptr;
        });
    }

    return env;
}

inline std::map<std::string, std::string> android_background_window_environment() {
    if (!android_offscreen_host() || std::getenv("SDL_VIDEO_DRIVER") ||
        std::getenv("SDL_VIDEODRIVER")) {
        return {};
    }

    std::map<std::string, std::string> env{{"SDL_VIDEO_DRIVER", "offscreen"}};

    if (!std::getenv("EGL_PLATFORM")) {
        env.emplace("EGL_PLATFORM", "surfaceless");
    }

    return env;
}
} // namespace voyemu::os

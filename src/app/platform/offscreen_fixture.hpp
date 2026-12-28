#pragma once

#include "os/platform.hpp"
#include "os/process.hpp"
#include <stdexcept>

namespace voyemu::test {
// Direct test invocations bypass CTest. Set the inherited environment before starting SDL or
// spawning the CLI: a background Cocoa application can still activate itself and the Dock.
inline void isolate_macos_video() {
    if (os::platform_name == "macOS" &&
        (!os::set_environment_variable("SDL_VIDEO_DRIVER", "offscreen") ||
         !os::set_environment_variable("SDL_RENDER_DRIVER", "software") ||
         !os::set_environment_variable("SDL_MAC_BACKGROUND_APP", "1") ||
         !os::set_environment_variable("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", "0") ||
         !os::set_environment_variable("SDL_WINDOW_ACTIVATE_WHEN_RAISED", "0"))) {
        throw std::runtime_error("cannot isolate the SDL fixture from the desktop");
    }
}
} // namespace voyemu::test

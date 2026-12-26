#pragma once
#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cfloat>
#include <optional>
#include <string_view>
#include <utility>

namespace voyemu::window {
// SDL rounds the framebuffer dimensions independently, even at a uniform display scale.
struct InputSize {
    int width{}, height{}, pixel_width{}, pixel_height{};

    static InputSize read(SDL_Window *window) {
        InputSize size;
        SDL_GetWindowSize(window, &size.width, &size.height);
        SDL_GetWindowSizeInPixels(window, &size.pixel_width, &size.pixel_height);

        return size;
    }

    explicit operator bool() const {
        return width > 0 && height > 0 && pixel_width > 0 && pixel_height > 0;
    }

    double density_x() const {
        return double(pixel_width) / width;
    }

    double density_y() const {
        return double(pixel_height) / height;
    }

    std::pair<double, double> pixels(double x, double y) const {
        return {x * density_x(), y * density_y()};
    }

    std::pair<float, float> window_point(double x, double y) const {
        return {float(x / density_x()), float(y / density_y())};
    }
};

// Ignore stale events from a closed screens window as well as unrelated SDL windows.
inline bool foreign_window_event(const SDL_Event &event, SDL_WindowID window) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return event.button.windowID != window;
    case SDL_EVENT_MOUSE_MOTION:
        return event.motion.windowID != window;
    default:
        return event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST &&
               event.window.windowID != window;
    }
}

// ImGui's SDL3 backend exposes a setter but no getter. Match its initialization policy.
inline auto default_capture_mode(std::string_view driver) {
    if (driver.starts_with("x11")) {
        return ImGui_ImplSDL3_MouseCaptureMode_EnabledAfterDrag;
    }

    return driver.starts_with("windows") || driver.starts_with("cocoa") ||
                           driver.starts_with("DIVE") || driver.starts_with("VMAN")
                   ? ImGui_ImplSDL3_MouseCaptureMode_Enabled
                   : ImGui_ImplSDL3_MouseCaptureMode_Disabled;
}

inline void capture_guest_mouse(bool enabled, std::string_view driver, auto set_mode,
                                auto capture) {
    if (enabled) {
        // Disabling itself releases capture. Do it before taking ownership, never in NewFrame.
        set_mode(ImGui_ImplSDL3_MouseCaptureMode_Disabled);
        capture(true);
    } else {
        capture(false);
        set_mode(default_capture_mode(driver));
    }
}

// AddMousePosEvent floors window coordinates. Keep the original sample in order until
// normalize_mouse_events maps the queue once, before NewFrame floors logical coordinates.
inline void queue_mouse_position(const auto &sample) {
    auto &context = *ImGui::GetCurrentContext();

    if (!context.IO.AppAcceptingEvents) {
        return;
    }

    const auto source = sample.which == SDL_TOUCH_MOUSEID ? ImGuiMouseSource_TouchScreen
                                                          : ImGuiMouseSource_Mouse;
    context.IO.AddMouseSourceEvent(source);
    ImGuiInputEvent event;
    event.Type = ImGuiInputEventType_MousePos;
    event.Source = ImGuiInputSource_Mouse;
    event.EventId = context.InputEventsNextEventId++;
    event.MousePos = {sample.x, sample.y, source};
    context.InputEventsQueue.push_back(event);
}

// Preserve an accepted, active mouse release before a leave in the same SDL batch.
class MouseReleaseOrder {
public:
    explicit MouseReleaseOrder(SDL_WindowID window)
        : window_(window), held_(ImGui::GetActiveID() && ImGui::GetIO().MouseDown[0]) {}

    bool process(const SDL_Event &event) {
        if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == window_) {
            queue_mouse_position(event.motion);

            return true;
        }

        if (!ImGui_ImplSDL3_ProcessEvent(&event)) {
            return false;
        }

        switch (event.type) {
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (held_ && event.button.windowID == window_ &&
                event.button.button == SDL_BUTTON_LEFT) {
                release_ = event.button;
                held_ = false;
            }

            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            if (event.window.windowID == window_) {
                before_leave_ = bool(release_);
                held_ = false;
            }

            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            held_ = false;
            [[fallthrough]];
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
            release_.reset();
            before_leave_ = false;
            break;
        default:
            break;
        }

        return true;
    }

    // Run after the platform backend has queued its mouse-off position.
    bool restore_position(int width, int height) const {
        if (!before_leave_ || !release_ ||
            !(release_->x >= 0 && release_->x < width && release_->y >= 0 &&
              release_->y < height)) {
            return false;
        }

        const auto &events = ImGui::GetCurrentContext()->InputEventsQueue;

        if (std::none_of(events.begin(), events.end(), [](const ImGuiInputEvent &event) {
                return event.Type == ImGuiInputEventType_MousePos &&
                       event.MousePos.PosX == -FLT_MAX && event.MousePos.PosY == -FLT_MAX;
            })) {
            return false;
        }

        queue_mouse_position(*release_);

        return true;
    }

    // Run after NewFrame so the next frame clears hover and cannot repeat the click.
    static void clear_hover() {
        ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }

private:
    SDL_WindowID window_;
    bool held_, before_leave_{};
    std::optional<SDL_MouseButtonEvent> release_;
};
// Synthetic SDL clicks leave the physical cursor where it was.
class SmokeClickRelease {
public:
    void queued(Uint64 timestamp, SDL_WindowID window) {
        timestamp_ = timestamp;
        window_ = window;
    }

    void receive(const SDL_Event &event) {
        if (timestamp_ && event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
            event.button.windowID == window_ && event.button.button == SDL_BUTTON_LEFT &&
            event.button.timestamp == *timestamp_) {
            timestamp_.reset();
            received_ = true;
        }
    }

    void new_frame() {
        if (!std::exchange(received_, false)) {
            ImGui::NewFrame();

            return;
        }

        // The platform backend can queue the physical cursor position after the synthetic UP.
        // Let ImGui consume the release in this frame and the later position in the next one.
        auto &io = ImGui::GetIO();
        const bool previous = io.ConfigInputTrickleEventQueue;
        io.ConfigInputTrickleEventQueue = true;
        ImGui::NewFrame();
        io.ConfigInputTrickleEventQueue = previous;
    }

private:
    std::optional<Uint64> timestamp_;
    SDL_WindowID window_{};
    bool received_{};
};
} // namespace voyemu::window

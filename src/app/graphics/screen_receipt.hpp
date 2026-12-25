#pragma once
#include "screen_navigation.hpp"
#include <cstddef>
#include <cstdint>

namespace voyemu::graphics {
// Measurement support for the 354 native Screen stream: count how many pixels
// actually changed inside the measured navigation region between two
// consecutive native captures and between two consecutive producer frames.
// The counters carry no verdict: a native change measured while the region
// holds the show is what separates a frame that reached the stock Screen
// composition from a guest-side underlay blend or a bare presentation ACK,
// which never touch the native capture. All geometry comes from the measured
// binding (ScreenNavigation) and the streamed OEM BMP (1920x720, top-down,
// 4 bytes per pixel); nothing is assumed or thresholded here.

inline std::uint64_t screen_rect_delta(const unsigned char *a, const unsigned char *b,
                                       std::uint64_t stride_a, std::uint64_t stride_b, unsigned x,
                                       unsigned y, unsigned width, unsigned height) {
    if (!a || !b || !width || !height || stride_a < static_cast<std::uint64_t>(width) * 4 ||
        stride_b < static_cast<std::uint64_t>(width) * 4) {
        return 0;
    }

    std::uint64_t changed = 0;

    for (unsigned row = 0; row < height; ++row) {
        const unsigned char *left = a + static_cast<std::uint64_t>(y + row) * stride_a +
                                    static_cast<std::uint64_t>(x) * 4;
        const unsigned char *right = b + static_cast<std::uint64_t>(y + row) * stride_b +
                                     static_cast<std::uint64_t>(x) * 4;

        for (unsigned column = 0; column < width; ++column) {
            const std::size_t at = static_cast<std::size_t>(column) * 4;

            if (left[at] != right[at] || left[at + 1] != right[at + 1] ||
                left[at + 2] != right[at + 2] || left[at + 3] != right[at + 3]) {
                ++changed;
            }
        }
    }

    return changed;
}

// Map the measured show region into producer-frame coordinates using the same
// rotation equations the underlay blend applies (clockwise 0/90/180/270).
// The measured show region addressed in unrotated producer-frame coordinates.
struct ScreenRegionSource {
    unsigned x{}, y{}, width{}, height{};
};

// Map the measured show region into producer-frame coordinates using the same
// rotation equations the underlay blend applies (clockwise 0/90/180/270).
inline ScreenRegionSource screen_region_source(const ScreenNavigation &navigation) {
    const media::NavigationGeometry &g = navigation.geometry;
    const ScreenRegion &r = navigation.region;
    ScreenRegionSource out;

    switch (g.rotation_degrees) {
    case 90:
        // display(x, y) comes from source(y, height-1-x).
        out = {r.y, g.height - r.x - r.width, r.height, r.width};
        break;
    case 270:
        // display(x, y) comes from source(width-1-y, x).
        out = {g.width - r.y - r.height, r.x, r.height, r.width};
        break;
    case 180:
        // display(x, y) comes from source(width-1-x, height-1-y).
        out = {g.width - r.x - r.width, g.height - r.y - r.height, r.width, r.height};
        break;
    default:
        out = {r.x, r.y, r.width, r.height};
        break;
    }

    return out;
}

// Choose the measured rectangle for the native receipt: the binding show
// rectangle when the binding provides a valid one, otherwise the video-input
// geometry of the OEM screen capture. The fallback only restores a measurable
// area while the layout is empty; it carries no receipt and never replaces a
// bound region. The caller keeps the distinction in the report
// ("binding" vs "video-input").
inline ScreenRegion screen_receipt_region(const ScreenRegion &binding, unsigned display_width,
                                          unsigned display_height, bool &bound) {
    if (binding.width != 0 && binding.height != 0 && binding.x <= display_width - binding.width &&
        binding.y <= display_height - binding.height) {
        bound = true;

        return binding;
    }

    bound = false;

    return ScreenRegion{0, 0, display_width, display_height, ScreenAlphaUnknown};
}
} // namespace voyemu::graphics

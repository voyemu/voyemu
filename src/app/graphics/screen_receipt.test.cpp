#include "screen_receipt.hpp"
#include "navigation_source.hpp"
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace voyemu;
using namespace voyemu::graphics;

static media::NavigationGeometry geometry(unsigned width, unsigned height, unsigned stride,
                                          unsigned rotation) {
    media::NavigationGeometry g;

    g.width = width;
    g.height = height;
    g.stride_bytes = stride;
    g.rotation_degrees = rotation;

    return g;
}

int main() {
    const unsigned width = 1920, height = 720, stride = width * 4;
    std::vector<unsigned char> flat(std::size_t(width) * height * 4, 0);

    // Identical buffers report no change.
    assert(screen_rect_delta(flat.data(), flat.data(), stride, stride, 0, 0, 1920, 720) == 0);

    // One pixel changed inside the counted rectangle counts once.
    ScreenRegion region{320, 0, 1280, 720, ScreenStraight};
    flat[(std::size_t(100) * width + 700) * 4] = 0x40;
    assert(screen_rect_delta(flat.data(), flat.data(), stride, stride, region.x, region.y,
                             region.width, region.height) == 0);
    std::vector<unsigned char> changed = flat;
    changed[(std::size_t(240) * width + 900) * 4 + 2] = 0xff;
    assert(screen_rect_delta(flat.data(), changed.data(), stride, stride, region.x, region.y,
                             region.width, region.height) == 1);
    assert(screen_rect_delta(changed.data(), flat.data(), stride, stride, region.x, region.y,
                             region.width, region.height) == 1);

    // Changes outside the measured rectangle stay invisible to the probe.
    changed[(std::size_t(30) * width + 90) * 4] = 0x11;
    changed[(std::size_t(100) * width + 5) * 4] = 0x22;
    assert(screen_rect_delta(flat.data(), changed.data(), stride, stride, region.x, region.y,
                             region.width, region.height) == 1);

    // Alpha-only changes count: the stock composition reports them like color.
    changed[(std::size_t(240) * width + 900) * 4 + 0] = 0;
    changed[(std::size_t(240) * width + 900) * 4 + 1] = 0;
    changed[(std::size_t(240) * width + 900) * 4 + 2] = 0;
    changed[(std::size_t(240) * width + 900) * 4 + 3] = 0x80;
    assert(screen_rect_delta(flat.data(), changed.data(), stride, stride, region.x, region.y,
                             region.width, region.height) == 1);

    // Different strides are supported: the same change under padding.
    std::vector<unsigned char> even(std::size_t(width) * height * 4, 0);
    std::vector<unsigned char> padded(std::size_t(width + 16) * height * 4, 0);
    const unsigned padded_stride = (width + 16) * 4;
    padded[(std::size_t(240) * (width + 16) + 900) * 4 + 2] = 0xff;
    region = ScreenRegion{0, 0, width, height, ScreenStraight};
    assert(screen_rect_delta(even.data(), padded.data(), stride, padded_stride, 0, 0, width,
                             height) == 1);
    assert(screen_rect_delta(nullptr, padded.data(), stride, padded_stride, 0, 0, width, height) ==
           0);
    assert(screen_rect_delta(even.data(), padded.data(), 4, padded_stride, 0, 0, width, height) ==
           0);
    assert(screen_rect_delta(even.data(), padded.data(), stride, padded_stride, 0, 0, 0, height) ==
           0);

    // Region mapping into producer coordinates: straight, rotated-90 swap and
    // the mirrored rectangle of a 180-degree producer.
    ScreenNavigation navigation;
    navigation.geometry = geometry(1920, 720, stride, 0);
    navigation.region = ScreenRegion{320, 0, 1280, 720, ScreenStraight};
    auto straight = screen_region_source(navigation);
    assert(straight.x == 320 && straight.y == 0 && straight.width == 1280 &&
           straight.height == 720);

    navigation.geometry = geometry(720, 1920, 720 * 4, 90);
    auto quarter = screen_region_source(navigation);
    assert(quarter.width == 720 && quarter.height == 1280 && quarter.x == 0 && quarter.y == 320);

    navigation.geometry = geometry(720, 1920, 720 * 4, 270);
    auto rotated = screen_region_source(navigation);
    assert(rotated.width == 720 && rotated.height == 1280 && rotated.x == 0 && rotated.y == 320);

    navigation.geometry = geometry(1920, 720, stride, 180);
    auto mirrored = screen_region_source(navigation);
    assert(mirrored.width == 1280 && mirrored.height == 720 && mirrored.x == 320 &&
           mirrored.y == 0);

    // Receipt region choice: a valid binding rectangle stays authoritative,
    // an empty or out-of-bounds binding falls back to the video-input geometry
    // of the screen capture instead of blinding the probe.
    bool bound = false;
    ScreenRegion chosen = screen_receipt_region(navigation.region, 1920, 720, bound);
    assert(bound && chosen.x == 320 && chosen.y == 0 && chosen.width == 1280 &&
           chosen.height == 720 && chosen.alpha == ScreenStraight);

    for (const ScreenRegion &empty : {ScreenRegion{0, 0, 0, 0, ScreenAlphaUnknown},
                                      ScreenRegion{0, 0, 0, 720, ScreenAlphaUnknown},
                                      ScreenRegion{0, 0, 1920, 0, ScreenAlphaUnknown}}) {
        ScreenNavigation blank;
        blank.region = empty;
        ScreenRegion fallback(screen_receipt_region(blank.region, 1920, 720, bound));
        assert(!bound && fallback.x == 0 && fallback.y == 0 && fallback.width == 1920 &&
               fallback.height == 720);
    }

    ScreenRegion outside{100, 100, 1920, 720, ScreenStraight};
    ScreenRegion clamped(screen_receipt_region(outside, 1920, 720, bound));
    assert(!bound && clamped.width == 1920 && clamped.height == 720);

    std::cout << "screen_receipt ok\n";

    return 0;
}

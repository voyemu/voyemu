#pragma once
#include "screen_navigation.h"
/* NOLINTBEGIN(modernize-use-nullptr): C source without nullptr, also included by C++ tests. */
/* The caller owns three disjoint buffers. A null result always means publish
 * the original Screen, never reuse scratch. */
typedef struct {
    const unsigned char *pixels;
    unsigned width, height, stride, clockwise;
    enum ScreenOrder order;
    usize bytes;
} ScreenSource;

/* 'current' must recheck the same immutable binding and frame, not just seq8.
 * Publication itself must be serialized with clear by the owning host worker. */
static inline const unsigned char *screen_underlay(const unsigned char *screen, usize screen_bytes,
                                                   ScreenRegion region, ScreenSource source,
                                                   unsigned char *scratch, usize capacity,
                                                   int (*current)(void *), void *ticket) {
    const unsigned width = 1920, height = 720;
    const usize bytes = (usize)width * height * 4;
    const unsigned angle = source.clockwise;
    const int swap = angle == 90 || angle == 270;

    if (!screen || !scratch || !source.pixels || !current || !ticket || screen_bytes != bytes ||
        capacity != bytes || scratch == screen || scratch == source.pixels ||
        (region.alpha != ScreenStraight && region.alpha != ScreenPremultiplied) ||
        (source.order != ScreenBgra && source.order != ScreenRgba) ||
        (angle != 0 && angle != 180 && !swap) || !region.width || !region.height ||
        region.width > width || region.height > height || region.x > width - region.width ||
        region.y > height - region.height ||
        source.width != (swap ? region.height : region.width) ||
        source.height != (swap ? region.width : region.height) ||
        source.stride < source.width * 4 || source.stride > 65536 ||
        source.bytes != (usize)source.height * source.stride ||
        source.bytes > (usize)64 * 1024 * 1024 || !current(ticket)) {
        return 0;
    }

    __builtin_memcpy(scratch, screen, bytes);

    for (unsigned y = 0; y < region.height; ++y) {
        for (unsigned x = 0; x < region.width; ++x) {
            const unsigned sx = angle == 90    ? y
                                : angle == 180 ? source.width - 1 - x
                                : angle == 270 ? source.width - 1 - y
                                               : x;
            const unsigned sy = angle == 90    ? source.height - 1 - x
                                : angle == 180 ? source.height - 1 - y
                                : angle == 270 ? x
                                               : y;
            const unsigned char *bottom = source.pixels + (usize)sy * source.stride + (usize)sx * 4;
            unsigned char *out = scratch + (usize)((region.y + y) * width + region.x + x) * 4;
            const unsigned a = out[3];

            if (bottom[3] != 255) {
                return 0;
            }

            for (unsigned c = 0; c < 3; ++c) {
                if (region.alpha == ScreenPremultiplied && out[c] > a) {
                    return 0;
                }

                const unsigned top = out[c] * (region.alpha == ScreenStraight ? a : 255u);
                const unsigned under = bottom[source.order == ScreenRgba ? 2 - c : c];
                out[c] = (unsigned char)((top + under * (255 - a) + 127) / 255);
            }

            out[3] = 255;
        }
    }

    return current(ticket) ? scratch : 0;
}

/* NOLINTEND(modernize-use-nullptr) */

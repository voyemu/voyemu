#pragma once
#include <stddef.h>
/* Private little-endian Screen RPC. Only a successful sequenced 354 can invite
 * a pull on its next read. Never send a guest pointer or a public display ID. */
enum {
    ScreenPull = 369,
    ScreenCheck = 370,
    ScreenNavRead = 371,
    ScreenNavCommit = 372,
    ScreenNavReceipt = 373
};
// A different length from the legacy 8-byte scratch invitation. Old guests
// ignore this record; no NAV pixel can fall back to post-capture mixing.
struct ScreenNavOffer {
    unsigned long long show, number;
    unsigned width, height;
};

// Diagnostic checksum of canonical opaque RGBA pixels. The guest samples the
// actual Screen render buffer (BGRA rows), not its incoming RPC staging area.
static inline unsigned screen_nav_checksum(const unsigned char *pixels, unsigned width,
                                           unsigned height, unsigned stride, int bgra) {
    unsigned checksum = 2166136261u;

    for (unsigned y = 0; y < height; ++y) {
        const unsigned char *p = pixels + (size_t)y * stride;

        for (unsigned x = 0; x < width; ++x, p += 4) {
            unsigned word = p[bgra ? 2 : 0] | ((unsigned)p[1] << 8) |
                            ((unsigned)p[bgra ? 0 : 2] << 16) | ((unsigned)p[3] << 24);
            checksum = (checksum ^ word) * 16777619u;
        }
    }

    return checksum;
}

// Top-down ImageReader rows, unlike the bottom-up GLES readback. Do not
// scale, blend, or use a single pixel of the native display as input.
static inline int screen_nav_rows(unsigned char *out, unsigned stride, const unsigned char *rgba,
                                  unsigned width, unsigned height) {
    if (!out || !rgba || !width || !height || width > 1920 || height > 720 || stride < 4 * width ||
        stride > 65536) {
        return 0;
    }

    for (unsigned y = 0; y < height; ++y) {
        unsigned char *p = out + (size_t)y * stride;

        for (unsigned x = 0; x < width; ++x, p += 4, rgba += 4) {
            if (rgba[3] != 255) {
                return 0;
            }

            p[0] = rgba[2];
            p[1] = rgba[1];
            p[2] = rgba[0];
            p[3] = rgba[3];
        }
    }

    return 1;
}

enum ScreenAlpha {
    ScreenAlphaUnknown,
    ScreenStraight,
    ScreenPremultiplied
};
enum ScreenOrder {
    ScreenOrderUnknown,
    ScreenBgra,
    ScreenRgba
};
typedef struct {
    unsigned x, y, width, height;
    enum ScreenAlpha alpha;
} ScreenRegion;
typedef struct {
    unsigned long long ticket;
    ScreenRegion region;
    unsigned width, height, stride, clockwise;
    enum ScreenOrder order;
} ScreenPullReply;

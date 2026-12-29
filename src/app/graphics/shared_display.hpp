#pragma once
#include "frame_transport.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <vector>

namespace voyemu::graphics {
// OpenWF client/port and QDI display/node/layer are independent namespaces.
// Android display IDs, Screen windows and EGL image handles are not routes.
struct PlaneRoute {
    unsigned client, port, display, node, layer, z;
    bool operator==(const PlaneRoute &) const = default;
};

inline constexpr PlaneRoute la_output{0x7815, 3, 2, 1, 5, 5};
inline constexpr PlaneRoute cluster_base{0x78ff, 1, 2, 1, 6, 7};
inline constexpr PlaneRoute cluster_overlay{0x78ff, 1, 2, 1, 14, 8};

enum class PlaneFormat {
    rgba,
    bgra
};
enum class PlaneAlpha {
    opaque,
    straight,
    premultiplied
};
using DisplayClock = std::chrono::steady_clock;

struct PlaneOwner {
    std::uint64_t generation, pid, incarnation;
    bool operator==(const PlaneOwner &) const = default;

    bool valid() const {
        return generation && pid && incarnation;
    }
};

// The lifetime of the binding is one OEM show, not the wrapping sequence byte.
struct DisplayBinding {
    // Emulator output and WFD client, not the Baidu process or the Screen exporter.
    PlaneOwner android, cluster;
    std::uint64_t show;
    bool operator==(const DisplayBinding &) const = default;
};

struct DisplayPlane {
    PlaneRoute route;
    PlaneOwner owner;
    std::uint64_t buffer, commit;
    unsigned width, height, stride;
    PlaneFormat format;
    PlaneAlpha alpha;
    DisplayClock::time_point sampled, expires;
    std::span<const std::byte> pixels;
};

inline bool valid_plane(const DisplayPlane &plane, bool android, DisplayClock::time_point now) {
    return plane.owner.valid() && plane.buffer && plane.commit && plane.sampled <= now &&
           plane.sampled >= now - std::chrono::milliseconds(250) && plane.expires > now &&
           plane.expires <= plane.sampled + std::chrono::milliseconds(250) &&
           plane.width == frames::width && plane.height == frames::height &&
           plane.stride >= frames::stride && plane.stride <= 65536 && plane.stride % 4 == 0 &&
           plane.pixels.data() &&
           plane.pixels.size() == std::size_t(plane.stride) * frames::height &&
           (plane.format == PlaneFormat::bgra || plane.format == PlaneFormat::rgba) &&
           (plane.alpha == PlaneAlpha::opaque ||
            (!android &&
             (plane.alpha == PlaneAlpha::straight || plane.alpha == PlaneAlpha::premultiplied)));
}

// One worker, one display generation. The caller retains all source buffers
// until return and serializes publication with revocation. No plane is cached
// across a commit, including an absent or explicitly unbound overlay.
class SharedDisplay {
public:
    // The caller supplies the complete active plane set of one atomic latch.
    // Check both acquire fences again after blending, immediately before flip.
    template <class Current, class Flip>
    bool present(const DisplayBinding &binding, std::span<const DisplayPlane> planes,
                 Current current, Flip flip) {
        if (!binding.android.valid() || !binding.cluster.valid() || !binding.show ||
            binding.show <= retired_ || (planes.size() != 2 && planes.size() != 3)) {
            return false;
        }

        if (active_.show && binding != active_) {
            revoke();

            if (binding.show <= retired_) {
                return false;
            }
        }

        std::array<const DisplayPlane *, 3> ordered{};
        const auto now = DisplayClock::now();
        auto expires = DisplayClock::time_point::max();

        for (const auto &plane : planes) {
            const unsigned index = plane.route == la_output         ? 0
                                   : plane.route == cluster_base    ? 1
                                   : plane.route == cluster_overlay ? 2
                                                                    : 3;

            if (index >= ordered.size() || ordered[index] ||
                plane.owner != (index ? binding.cluster : binding.android) ||
                !valid_plane(plane, index == 0, now)) {
                return false;
            }

            expires = std::min(expires, plane.expires);
            ordered[index] = &plane;
        }

        const auto *u = ordered[0], *q = ordered[1], *overlay = ordered[2];

        if (!u || !q ||
            (overlay && (q->commit != overlay->commit || q->buffer == overlay->buffer)) ||
            u->commit < android_commit_ || q->commit < cluster_commit_ ||
            (u->commit == android_commit_ && q->commit == cluster_commit_) || !current()) {
            return false;
        }

        // Independent clocks permit one source to advance while the other
        // remains latched. Never allow a new buffer, layout, time or overlay
        // to ride an old commit. The importer pins the immutable allocations.
        std::array<Latched, 3> next{};

        for (unsigned i = 0; i < ordered.size(); ++i) {
            if (const auto *p = ordered[i]) {
                next[i] = {p->buffer, p->stride, p->format, p->alpha, p->sampled, p->expires};
            }

            if ((i ? q->commit == cluster_commit_ : u->commit == android_commit_) &&
                next[i] != latched_[i]) {
                return false;
            }

            if (ordered[i] && next[i].sampled < latched_[i].sampled) {
                return false;
            }
        }

        scratch_.resize(frames::pixel_bytes);

        for (const auto *plane : ordered) {
            if (plane && !blend(*plane)) {
                return false;
            }
        }

        if (!current() || DisplayClock::now() >= expires) {
            return false;
        }

        active_ = binding;
        latched_ = next;
        android_commit_ = u->commit;
        cluster_commit_ = q->commit;
        flip(std::span<const std::byte>(scratch_), expires);

        return true;
    }

    void revoke() {
        retired_ = std::max(retired_, active_.show);
        active_ = {};
        latched_ = {};
        android_commit_ = cluster_commit_ = 0;
    }

private:
    struct Latched {
        std::uint64_t buffer;
        unsigned stride;
        PlaneFormat format;
        PlaneAlpha alpha;
        DisplayClock::time_point sampled, expires;
        bool operator==(const Latched &) const = default;
    };
    std::array<Latched, 3> latched_{};
    DisplayBinding active_{};
    std::uint64_t retired_{}, android_commit_{}, cluster_commit_{};
    std::vector<std::byte> scratch_;

    bool blend(const DisplayPlane &plane) {
        for (std::size_t y = 0; y < frames::height; ++y) {
            auto *dst = reinterpret_cast<unsigned char *>(scratch_.data()) + y * frames::stride;
            const auto *src = reinterpret_cast<const unsigned char *>(plane.pixels.data()) +
                              y * plane.stride;

            for (unsigned x = 0; x < frames::width; ++x, src += 4, dst += 4) {
                const unsigned a = src[3];

                if (plane.alpha == PlaneAlpha::opaque && a != 255) {
                    return false;
                }

                for (unsigned c = 0; c < 3; ++c) {
                    const unsigned value = src[plane.format == PlaneFormat::rgba ? 2 - c : c];

                    if (plane.alpha == PlaneAlpha::premultiplied && value > a) {
                        return false;
                    }

                    const unsigned top = value * (plane.alpha == PlaneAlpha::straight ? a : 255);
                    dst[c] = static_cast<unsigned char>((top + dst[c] * (255 - a) + 127) / 255);
                }

                dst[3] = 255;
            }
        }

        return true;
    }
};
} // namespace voyemu::graphics

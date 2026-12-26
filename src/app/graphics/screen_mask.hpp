#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace voyemu::graphics {
// Top-left origin, row-major tiles. RGB>A can falsify premultiplication, not prove it.
struct ScreenMask {
    static constexpr unsigned columns = 12, rows = 6;
    std::array<std::uint32_t, std::size_t(columns) * rows> transparent{}, partial{}, opaque{};
    std::uint32_t rgb_above_alpha = 0, rgb_nonzero = 0;
    std::uint32_t signature = 2166136261u; // Same sparse signature as the guest.
    std::uint64_t alpha_hash = 14695981039346656037ULL, color_hash = 14695981039346656037ULL;
};

inline std::optional<ScreenMask> screen_mask(std::span<const std::byte> pixels, unsigned width,
                                             unsigned height, unsigned stride, bool bottom_up) {
    if (!width || !height || width > 8192 || height > 8192 || stride < width * 4 ||
        stride > 65536 || pixels.size() != std::size_t(stride) * height) {
        return {};
    }

    ScreenMask result;

    for (unsigned y = 0; y < height; ++y) {
        const auto *row = pixels.data() + std::size_t(bottom_up ? height - 1 - y : y) * stride;
        const unsigned base = y * ScreenMask::rows / height * ScreenMask::columns;

        for (unsigned x = 0; x < width; ++x) {
            const auto *p = row + std::size_t(x) * 4;
            const auto alpha = std::to_integer<unsigned>(p[3]);
            const auto tile = base + x * ScreenMask::columns / width;
            ++(alpha == 0     ? result.transparent
               : alpha == 255 ? result.opaque
                              : result.partial)[tile];
            result.rgb_above_alpha += p[0] > p[3] || p[1] > p[3] || p[2] > p[3];
            result.rgb_nonzero += (p[0] | p[1] | p[2]) != std::byte{};
            result.alpha_hash = (result.alpha_hash ^ alpha) * 1099511628211ULL;
            const unsigned color = std::to_integer<unsigned>(p[0]) |
                                   (std::to_integer<unsigned>(p[1]) << 8) |
                                   (std::to_integer<unsigned>(p[2]) << 16);
            result.color_hash = (result.color_hash ^ color) * 1099511628211ULL;

            if (y % 13 == 0 && x % 17 == 0) {
                result.signature = (result.signature ^ alpha) * 16777619u;
            }
        }
    }

    return result;
}
} // namespace voyemu::graphics

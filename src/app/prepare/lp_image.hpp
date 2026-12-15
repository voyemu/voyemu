#pragma once
#include "model.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
namespace voyemu {
struct LpPartitionView {
    std::uint64_t offset = 0, bytes = 0, super_offset = 0, super_bytes = 0;
    std::string name, metadata_sha256;
};
enum class LpDeviceExtent {
    equal_gpt,
    padded_gpt,
};
// Strict immutable LP10.0, one physical device and one LINEAR extent per partition.
// Returns a bounded view into the original pinned GPT image; never copies an image.
// Read-only imports may opt into GPT padding beyond the LP block device.
LpPartitionView read_lp_partition(const std::filesystem::path &image, const std::string &sha256,
                                  std::string_view name = "system",
                                  LpDeviceExtent extent = LpDeviceExtent::equal_gpt);
enum class LpScratchPlacement {
    within_super,
    grow_terminal_super,
    grow_x86_sdk_terminal_super,
    grow_arm64_sdk_terminal_super,
};
inline constexpr std::uint64_t lp_scratch_size_limit = 2ULL << 30;
inline constexpr std::uint64_t lp_scratch_x86_sdk_size_limit = lp_scratch_size_limit +
                                                               (64ULL << 20);
inline constexpr std::uint64_t lp_scratch_arm_sdk_size_limit = 2144ULL << 20;
inline constexpr std::uint64_t lp_scratch_growth_limit = 256ULL << 20;
inline constexpr std::uint64_t lp_scratch_max_growth = 512ULL << 20;
// Disk growth is the aligned free-space deficit, bounded by the selected profile and RAW limit.
std::uint64_t lp_scratch_growth_bytes(std::uint64_t deficit, std::uint64_t alignment,
                                      std::uint64_t disk_bytes, std::uint64_t limit);

struct ScratchPlan {
    std::uint64_t bytes = 0;
    LpScratchPlacement placement = LpScratchPlacement::within_super;
    std::uint64_t growth_limit = 0;
};
// Predict both GPT copies and all LP slots from the pinned original, without writing.
Json expected_lp_scratch(const std::filesystem::path &image, const std::string &pin,
                         const ScratchPlan &plan);
void verify_lp_scratch(const std::filesystem::path &image, const std::string &pin,
                       const Json &expected);
// Preseed only a fresh unformatted scratch extent; never move existing payloads.
// Growth is only for a private raw candidate and requires both GPT copies.
// The extended x86 SDK placement requires the 512 MiB growth policy.
Json seed_lp_overlay_scratch(const std::filesystem::path &image, const std::string &sha256,
                             std::uint64_t bytes, LpScratchPlacement placement,
                             std::uint64_t growth_limit, const Json &expected = nullptr);

inline Json
seed_lp_overlay_scratch(const std::filesystem::path &image, const std::string &pin,
                        std::uint64_t bytes,
                        LpScratchPlacement placement = LpScratchPlacement::within_super) {
    return seed_lp_overlay_scratch(
            image, pin, bytes, placement,
            placement == LpScratchPlacement::within_super ? 0 : lp_scratch_growth_limit);
}
} // namespace voyemu

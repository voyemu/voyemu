#pragma once
#include "model.hpp"
#include <filesystem>
#include <string_view>

namespace voyemu {
// Writes the portable fetch kit of profile into destination: <destination>/payload/originals with
// this profile's pinned Android originals, <destination>/payload/qnx with its pinned QNX images
// when it declares a cluster, and the fetch.json manifest that build --source=<kit> reads back in
// place. The source originals are read and verified; nothing imports or modifies them.
Json write_exported_kit(const std::filesystem::path &root, std::string_view profile,
                        const std::filesystem::path &destination,
                        std::uint64_t reserve_bytes = 20ULL << 30);
} // namespace voyemu

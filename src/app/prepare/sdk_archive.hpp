#pragma once
#include "model.hpp"
#include <filesystem>
namespace voyemu {
// Compare a stripped installation with the pinned ZIP without staging another copy.
void verify_sdk_archive(const std::filesystem::path &archive, const std::string &sha256,
                        const std::filesystem::path &directory, std::uint64_t maximum_bytes);
// Fresh output only. Native compiler aliases are materialized; bundled interpreters/JAR tools are
// omitted.
Json extract_sdk_archive(const std::filesystem::path &archive, const std::string &sha256,
                         const std::filesystem::path &destination,
                         std::uint64_t reserve_bytes = 20ULL << 30,
                         std::uint64_t maximum_bytes = 8ULL << 30, bool strip_root = true);
} // namespace voyemu

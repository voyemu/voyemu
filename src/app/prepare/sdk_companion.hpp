#pragma once
#include "java_preparation.hpp"

namespace voyemu {
inline constexpr auto sdk_companion_directory = "sdk-companion";

// Materializes the target's pinned SDK companion files in the cache keyed by
// its resolved recipes and output pins. Owner inputs are read from their
// separately sealed firmware import.
void prepare_sdk_companion(const std::filesystem::path &root, const Json &profile,
                           const JavaPreparationRuntime &runtime, bool offline,
                           std::uint64_t reserve);
} // namespace voyemu

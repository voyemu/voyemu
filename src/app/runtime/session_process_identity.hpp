#pragma once
#include "model.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace voyemu::session_detail {
struct ProcessIdentityReader {
    std::function<std::optional<std::string>(std::int64_t)> start;
    std::function<std::filesystem::path(std::int64_t)> executable;
    std::function<std::vector<std::string>(std::int64_t)> arguments;
};

// The longest wait of a launch for its process to publish its executable and arguments.
inline constexpr std::chrono::milliseconds launch_identity_wait{5000};

// Reads the identity of a just launched process of one birth. It retries an incomplete or
// changing image until wait ends, then throws SESSION_PROCESS_IDENTITY_UNKNOWN, as it does at
// once for another birth; a process that exits throws SESSION_PROCESS_EXITED.
Json read_launch_process_identity(std::int64_t pid, const ProcessIdentityReader &reader,
                                  const std::optional<std::string> &expected_start = std::nullopt,
                                  std::chrono::milliseconds wait = launch_identity_wait);
} // namespace voyemu::session_detail

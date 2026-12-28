#pragma once
#include "os/process.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include <map>
#include <stdexcept>

namespace voyemu::upgrade_fixture {
inline void published_only(bool enabled) {
    if (!os::set_environment_variable("VOYEMU_UPGRADE_PUBLISHED_ONLY", enabled ? "1" : "")) {
        throw std::runtime_error("failed to select upgrade mode");
    }
}

// Include directory timestamps to catch even a temporary publication followed by rollback.
inline void expect_refusal(const std::filesystem::path &seed, const std::filesystem::path &launch,
                           std::string_view operation, const std::function<void()> &upgrade) {
    const auto snapshot = [&] {
        std::map<std::filesystem::path, std::pair<std::filesystem::file_time_type, std::string>>
                tree;

        for (const auto &base : {seed, launch}) {
            tree[base].first = std::filesystem::last_write_time(base);

            for (const auto &entry : std::filesystem::recursive_directory_iterator(base)) {
                tree[entry.path()] = {entry.last_write_time(),
                                      entry.is_directory() ? "" : sha256_file(entry.path())};
            }
        }

        return tree;
    };
    const auto before = snapshot();

    published_only(true);
    try {
        upgrade();
    } catch (const VoyemuError &error) {
        published_only(false);
        const std::string_view message(error.what());

        if (!message.starts_with("ASSET_UNPUBLISHED:") ||
            message.find(operation) == std::string_view::npos) {
            throw;
        }

        if (snapshot() != before) {
            throw std::runtime_error(std::string(operation) +
                                     " refused after modifying the machine");
        }

        return;
    }

    throw std::runtime_error(std::string(operation) + " accepted unpublished assets");
}
} // namespace voyemu::upgrade_fixture

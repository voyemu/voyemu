#pragma once
#include "logging.hpp"
#include "os/scratch_root.hpp"
#include "process.hpp"
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
namespace voyemu {
// Test fixture under an existing trusted temporary or build directory.
class ScratchDirectory {
public:
    explicit ScratchDirectory(
            std::string_view prefix,
            const std::filesystem::path &base = std::filesystem::temp_directory_path()) {
        if (prefix.empty() ||
            prefix.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
                    std::string_view::npos) {
            throw std::invalid_argument("invalid scratch directory prefix");
        }

        path_ = std::filesystem::canonical(base) / (std::string(prefix) + "-" + random_token());

        if (!root_.create(path_) || !root_.matches(path_) || !std::filesystem::is_empty(path_)) {
            throw std::runtime_error("fresh private fixture directory required: " + path_.string());
        }
    }

    ScratchDirectory(const ScratchDirectory &) = delete;
    ScratchDirectory &operator=(const ScratchDirectory &) = delete;

    // Removes the owned tree before reporting success and throws when it cannot be verified.
    void cleanup() {
        if (removed_) {
            return;
        }

        std::filesystem::path retired;

        if (!retire(retired)) {
            throw std::runtime_error("scratch directory cannot be retired: " + path_.string());
        }

        // The throwing overload reports a failed removal through the caller's handler.
        std::filesystem::remove_all(retired);
        removed_ = true;
    }

    ~ScratchDirectory() noexcept {
        if (removed_) {
            return;
        }

        try {
            std::filesystem::path retired;

            if (retire(retired)) {
                std::error_code ignored;
                std::filesystem::remove_all(retired, ignored);
            }
        } catch (...) {
            // Never retry removal when ownership is uncertain.
            logging::try_write(logging::Level::debug, "test", "cleanup.failed", "kind", "scratch");
        }
    }

    const std::filesystem::path &path() const noexcept {
        return path_;
    }

private:
    // Retire the public name first. Recheck after the exclusive rename so a swap at
    // that name cannot redirect recursive removal to the replacement.
    bool retire(std::filesystem::path &retired) {
        retired = path_.parent_path() / ("retired-" + random_token());

        return root_.matches(path_) && os::rename_exclusive(path_, retired) &&
               root_.matches(retired);
    }

    std::filesystem::path path_;
    os::ScratchRoot root_;
    bool removed_ = false;
};
} // namespace voyemu

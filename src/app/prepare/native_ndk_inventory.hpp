#pragma once
#include "error.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <algorithm>
#include <string>
namespace voyemu {
// The pinned official NDK archive of this host, whose inventory an external NDK must match.
inline const Json &native_ndk_archive() {
    if (os::dependency_system.empty()) {
        throw VoyemuError("DEPS_HOST", "macOS, Windows x64 or Linux x64 required");
    }

    return embedded_toolchain_manifest()
            .at("sdk")
            .at("archives")
            .at(std::string(os::dependency_system))
            .at("ndk");
}

// Reconstructs an upstream-format inventory without accepting it as a trust anchor.
inline Json inspect_external_ndk_inventory(const std::filesystem::path &ndk,
                                           const std::string &archive_pin,
                                           std::uint64_t archive_bytes) {
    Json files = Json::array();
    std::uint64_t total = 0;

    for (const auto &entry : std::filesystem::recursive_directory_iterator(ndk)) {
        const auto relative = entry.path().lexically_relative(ndk);
        const auto name = relative.generic_string();
        const auto status = entry.symlink_status();

        if (relative.empty() || relative.is_absolute() || relative != relative.lexically_normal() ||
            name.size() > 2048) {
            throw VoyemuError("DEPS_NDK_AUDIT", "unsafe inventory path");
        }

        for (const auto &part : relative) {
            if (part == "." || part == "..") {
                throw VoyemuError("DEPS_NDK_AUDIT", "unsafe inventory path");
            }
        }

        if (os::reparse_point(entry.path())) {
            throw VoyemuError("DEPS_NDK_AUDIT", "reparse point in NDK inventory");
        }

        if (std::filesystem::is_directory(status)) {
            continue;
        }

        if (files.size() >= 100000) {
            throw VoyemuError("DEPS_NDK_AUDIT", "inventory exceeds bound");
        }

        if (std::filesystem::is_symlink(status)) {
            const auto link = std::filesystem::read_symlink(entry.path());

            if (link.empty() || link.is_absolute()) {
                throw VoyemuError("DEPS_NDK_AUDIT", "relative alias required");
            }

            // Compare the literal alias and every member against the upstream inventory.
            // Do not follow an unverified chain, even to check the type of its destination.
            const auto target = (relative.parent_path() / link).lexically_normal();

            if (target.empty() || target == "." || *target.begin() == "..") {
                throw VoyemuError("DEPS_NDK_AUDIT", "alias escapes NDK or targets its root");
            }

            files.push_back({{"path", name}, {"link", link.string()}});
        } else {
            if (!std::filesystem::is_regular_file(status) ||
                std::filesystem::hard_link_count(entry.path()) != 1) {
                throw VoyemuError("DEPS_NDK_AUDIT", "ordinary unaliased file required");
            }

            const auto bytes = entry.file_size();

            if (bytes > (8ULL << 30) - total) {
                throw VoyemuError("DEPS_NDK_AUDIT", "inventory bytes exceed bound");
            }

            const auto identity = cache_file_identity(entry.path());
            const auto hash = sha256_file(entry.path());

            if (cache_file_identity(entry.path()) != identity) {
                throw VoyemuError("DEPS_NDK_AUDIT", "input changed while hashing");
            }

            files.push_back({{"path", name}, {"bytes", bytes}, {"sha256", hash}});
            total += bytes;
        }
    }

    std::sort(files.begin(), files.end(), [](const Json &a, const Json &b) {
        return a.at("path").get<std::string>() < b.at("path").get<std::string>();
    });

    return {{"schema", 1},
            {"kind", "audited-full-ndk"},
            {"archive_sha256", archive_pin},
            {"archive_bytes", archive_bytes},
            {"files", files},
            {"bytes", total},
            {"copied_bytes", 0}};
}
} // namespace voyemu

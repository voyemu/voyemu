#pragma once
// The pinned Android NDK of tests and CI recipes. The launcher installs no NDK: native guest
// components are CI-built release assets. Tests that compile a component, and the recipe of the
// android-native workflow, select the NDK of this host here and verify an external one against the
// inventory of its pinned official archive.
#include "error.hpp"
#include "model.hpp"
#include "native_ndk_inventory.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
namespace voyemu {
// A file of this host's NDK LLVM prebuilt bin directory, relative to the NDK root.
inline std::string native_ndk_tool(std::string_view name) {
    return "toolchains/llvm/prebuilt/" + std::string(os::ndk_host) + "/bin/" + std::string(name) +
           std::string(os::executable_suffix);
}

// The Pkg.Revision of the source.properties of an NDK, empty without one.
inline std::string native_ndk_revision(const std::filesystem::path &ndk) {
    const auto file = ndk / "source.properties";

    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) ||
        std::filesystem::hard_link_count(file) != 1 || std::filesystem::file_size(file) > 65536) {
        throw VoyemuError("DEPS_FILE", "ordinary bounded metadata required");
    }

    std::ifstream stream(file, std::ios::binary);
    std::string revision;

    for (std::string line; std::getline(stream, line);) {
        const auto at = line.find('=');

        if (at == std::string::npos) {
            continue;
        }

        const auto trim = [](std::string value) {
            const auto first = value.find_first_not_of(" \t\r");

            return first == std::string::npos
                           ? std::string{}
                           : value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
        };

        if (trim(line.substr(0, at)) == "Pkg.Revision") {
            if (!revision.empty()) {
                throw VoyemuError("DEPS_META", "duplicate metadata property");
            }

            revision = trim(line.substr(at + 1));
        }
    }

    return revision;
}

// The NDK of the native-sdk directory of root, or NDK_HOME, which must match the inventory of the
// pinned official archive of this host; the verified inventory is keyed by the full archive pin.
inline std::filesystem::path native_ndk_directory(const std::filesystem::path &root) {
    const auto version = embedded_toolchain_manifest().at("native").at("ndk").get<std::string>();
    const char *value = std::getenv("NDK_HOME");

    if (!value || !*value) {
        return root / ".local/toolchains/native-sdk/ndk" / version;
    }

    const std::filesystem::path ndk(value);

    if (!ndk.is_absolute() || ndk != ndk.lexically_normal() ||
        std::filesystem::canonical(ndk) != ndk || !std::filesystem::is_directory(ndk)) {
        throw VoyemuError("DEPS_NDK_PATH", "canonical NDK directory required");
    }

    for (const auto &at : os::ancestors(ndk)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
            throw VoyemuError("DEPS_NDK_PATH", "linked NDK root rejected");
        }
    }

    if (native_ndk_revision(ndk) != version) {
        throw VoyemuError("DEPS_VERSION", "external NDK revision differs from pin");
    }

    const auto &spec = native_ndk_archive();
    const auto archive_pin = spec.at("sha256").get<std::string>(),
               inventory_pin = spec.at("inventory_sha256").get<std::string>();
    const auto folder = pinned_asset_cache(root),
               receipt = folder / ("ndk-audit-" + archive_pin + ".json");
    Json audit;

    if (std::filesystem::exists(receipt)) {
        audit = read_private_json(receipt, 8 << 20);
    } else {
        audit = inspect_external_ndk_inventory(ndk, archive_pin,
                                               spec.at("archive_bytes").get<std::uint64_t>());

        if (sha256_bytes(audit.dump()) != inventory_pin) {
            throw VoyemuError("DEPS_NDK_AUDIT", "inventory differs from pinned upstream inventory");
        }

        ensure_private_directory(folder);
        const auto bytes = audit.dump();

        if (bytes.size() > (8ULL << 20)) {
            throw VoyemuError("DEPS_NDK_AUDIT", "inventory exceeds size limit");
        }

        publish_tool_bytes(root, receipt, bytes, inventory_pin);
    }

    if (sha256_bytes(audit.dump()) != inventory_pin || audit.at("kind") != "audited-full-ndk" ||
        audit.at("archive_sha256") != archive_pin || !audit.at("files").is_array() ||
        audit.at("files").size() > 100000) {
        throw VoyemuError("DEPS_NDK_AUDIT", "invalid pinned inventory");
    }

    std::set<std::string> expected;

    for (const auto &entry : audit.at("files")) {
        const auto name = entry.at("path").get<std::string>();
        const std::filesystem::path relative(name);

        if (relative.empty() || relative.is_absolute() || relative != relative.lexically_normal() ||
            !expected.insert(name).second) {
            throw VoyemuError("DEPS_NDK_AUDIT", "invalid inventory path");
        }

        for (const auto &part : relative) {
            if (part == ".." || part == ".") {
                throw VoyemuError("DEPS_NDK_AUDIT", "invalid inventory path");
            }
        }

        const auto file = ndk / relative;

        if (entry.contains("link")) {
            if (!std::filesystem::is_symlink(std::filesystem::symlink_status(file)) ||
                std::filesystem::read_symlink(file).generic_string() !=
                        entry.at("link").get<std::string>()) {
                throw VoyemuError("DEPS_NDK_LINK", "external alias changed");
            }

            const auto target = std::filesystem::canonical(file).lexically_relative(ndk);

            if (target.empty() || target.is_absolute() || *target.begin() == "..") {
                throw VoyemuError("DEPS_NDK_LINK", "external alias escapes NDK");
            }
        } else {
            if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) ||
                std::filesystem::hard_link_count(file) != 1 ||
                std::filesystem::file_size(file) != entry.at("bytes").get<std::uint64_t>()) {
                throw VoyemuError("DEPS_NDK_FILE", "external NDK file missing or changed");
            }

            const auto identity = cache_file_identity(file);

            if (sha256_file(file) != entry.at("sha256").get<std::string>() ||
                cache_file_identity(file) != identity) {
                throw VoyemuError("DEPS_NDK_FILE", "external NDK bytes changed");
            }
        }
    }

    std::size_t count = 0;

    for (const auto &entry : std::filesystem::recursive_directory_iterator(ndk)) {
        const auto status = entry.symlink_status();

        if (std::filesystem::is_directory(status)) {
            continue;
        }

        if ((!std::filesystem::is_regular_file(status) && !std::filesystem::is_symlink(status)) ||
            !expected.contains(entry.path().lexically_relative(ndk).generic_string())) {
            throw VoyemuError("DEPS_NDK_TREE", "extra or unsupported external NDK file");
        }

        ++count;
    }

    if (count != expected.size()) {
        throw VoyemuError("DEPS_NDK_TREE", "external NDK inventory differs");
    }

    for (const auto &required : {std::string("build/cmake/android.toolchain.cmake"),
                                 native_ndk_tool("clang"), native_ndk_tool("ld.lld")}) {
        if (!expected.contains(required) || !std::filesystem::is_regular_file(ndk / required)) {
            throw VoyemuError("DEPS_NDK_TOOL", "required NDK tool missing");
        }
    }

    return ndk;
}
} // namespace voyemu

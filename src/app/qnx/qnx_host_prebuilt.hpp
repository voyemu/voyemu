#pragma once
#include "check.hpp"
#include "download.hpp"
#include "error.hpp"
#include "model.hpp"
#include "owner_lock.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "toolchain_manifest.hpp"
#include "zip_archive.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
namespace voyemu {
// Pin {url, sha256} in engines, the qnxEngines object of toolchain.json, of the engine that the
// qnx-host workflow built from the recipe section of qnx-host.json and published, or null while
// that release is pending.
inline Json qnx_host_prebuilt_pin(const Json &engines, const std::string &section) {
    if (!engines.is_object() || !engines.contains(section)) {
        return nullptr;
    }

    return engines.at(section);
}

// The identity of an engine recipe: the SHA-256 of its JSON without the "url" members. A pin keeps
// its SHA-256 when its download location moves, so the engines built from a recipe stay valid.
inline std::string qnx_host_recipe_identity(const Json &recipe) {
    const auto without_urls = [](const auto &self, const Json &value) -> Json {
        if (value.is_object()) {
            Json result = Json::object();

            for (const auto &[key, member] : value.items()) {
                if (key != "url") {
                    result[key] = self(self, member);
                }
            }

            return result;
        }

        if (value.is_array()) {
            Json result = Json::array();

            for (const auto &member : value) {
                result.push_back(self(self, member));
            }

            return result;
        }

        return value;
    };

    return sha256_bytes(without_urls(without_urls, recipe).dump());
}

// Whether an installation record names recipe: its component_sha256 is the digest of the recipe it
// records, and that recipe has the identity of recipe.
inline bool qnx_host_receipt_names(const Json &receipt, const Json &recipe) {
    return receipt.is_object() && receipt.contains("recipe") &&
           receipt.contains("component_sha256") &&
           receipt.at("component_sha256") == sha256_bytes(receipt.at("recipe").dump()) &&
           qnx_host_recipe_identity(receipt.at("recipe")) == qnx_host_recipe_identity(recipe);
}

// The pin of section in the embedded toolchain.json.
inline Json qnx_host_prebuilt_pin(const std::string &section) {
    return qnx_host_prebuilt_pin(embedded_toolchain_manifest().value("qnxEngines", Json::object()),
                                 section);
}

// The QNX_HOST_ASSET_MISSING reason of every host: the launcher installs only the CI-built engine,
// and developers build an unpublished one with the CMake recipe of the qnx-host workflow.
inline std::string qnx_host_asset_missing_reason() {
    return "the QNX engine of this host comes from its CI-built release asset, which is not "
           "published yet; developers build it with the recipe of the qnx-host workflow, on macOS "
           "and Linux cmake -DHOST=<host> -DOUTPUT=<directory> -P src/dev/qnx/qnx-host-build.cmake; "
           "machines run without the cluster";
}

// Why deps cannot install the engine of this host, empty when it can: deps installs only the
// published prebuilt engine.
inline std::string qnx_host_asset_missing(const Json &prebuilt) {
    if (!prebuilt.is_null()) {
        return {};
    }

    return qnx_host_asset_missing_reason();
}

// An installed engine is named by its recipe and the selected asset; an engine of an earlier
// launcher without an asset keeps the recipe-only name. Receipts retain the complete digests so a
// matching path prefix never accepts another pin.
inline std::string qnx_host_cache_key(const std::string &component_sha256,
                                      const std::string &archive_sha256 = {}) {
    const Check require{"QNX_HOST"};

    require(sha256_text(component_sha256) &&
                    (archive_sha256.empty() || sha256_text(archive_sha256)),
            "engine cache identity differs");

    return component_sha256.substr(0, 12) +
           (archive_sha256.empty() ? "" : "-" + archive_sha256.substr(0, 12));
}

// Stable archive metadata names the companion without embedding this ZIP's hash or release tag.
inline std::string qnx_host_source_info(const std::string &host) {
    const Check require{"QNX_HOST"};

    require(host == "macos-arm64" || host == "linux-x64" || host == "windows-x64",
            "known source companion host required");
    const auto companion = "qnx-host-" + host + "-sources.tar";

    return "QNX host engine: " + host + "\nCorresponding sources: " + companion +
           "\nChecksum: " + companion + ".sha256\n\n" +
           "Download both files beside this binary ZIP from the same release.\n" +
           "Build instructions, the frozen recipe snapshot, patches and upstream source archives\n" +
           "are included in the source companion.\n";
}

// Installs the pinned engine asset, a ZIP of the installed engine files, with the asset installer
// and extracts its regular members into the fresh directory destination. The caller checks the
// files against its recipe; version names the engine on the console. transport replaces HTTPS in
// contract tests.
inline void extract_prebuilt_qnx_host(const std::filesystem::path &root, const Json &pin,
                                      const std::filesystem::path &destination, bool offline,
                                      std::uint64_t reserve, const std::string &host,
                                      const std::string &version = {},
                                      const DownloadTransport &transport = {}) {
    const auto info = qnx_host_source_info(host);
    const auto sha = pin.at("sha256").get<std::string>();
    const DownloadPin download{pin.at("url").get<std::string>(),
                               sha,
                               512ULL << 20,
                               DownloadEncoding::raw,
                               {},
                               "qnx_host",
                               version};
    const auto archive = install_pinned_asset(root, download, offline, reserve, transport);

    progress::report("extract", download_names(download));

    if (std::filesystem::exists(std::filesystem::symlink_status(destination))) {
        throw VoyemuError("QNX_HOST", "prebuilt engine destination exists");
    }

    const Check require{"QNX_HOST"};
    require(read_pinned_zip_entry(archive, sha, "SOURCE-INFO.txt", info.size()) == info,
            "engine source information differs");
    ensure_private_directory(destination);
    std::vector<ZipTreeEntry> members;

    for (const auto &entry : pinned_zip_inventory(archive, sha)) {
        if (entry.directory || entry.name == "SOURCE-INFO.txt") {
            continue;
        }

        members.push_back({entry.name, destination / entry.name, entry.bytes});
        ensure_private_directory(members.back().output.parent_path());
    }

    if (members.empty()) {
        throw VoyemuError("QNX_HOST", "prebuilt engine asset is empty");
    }

    extract_pinned_zip_tree(archive, sha, members, reserve);
}

inline std::filesystem::path prebuilt_qnx_directory(const std::filesystem::path &root,
                                                    const Json &component, const std::string &host,
                                                    const std::string &archive) {
    return root / ".local/toolchains" /
           ("qnx-host-" + host + "-" + component.at("version").get<std::string>() + "-" +
            qnx_host_cache_key(qnx_host_recipe_identity(component), archive));
}

// The macOS and Linux engine installation: the published asset of the prebuilt pin.
inline Json install_prebuilt_qnx_host(const std::filesystem::path &root, const Json &component,
                                      const Json &prebuilt, const std::string &host, bool offline,
                                      std::uint64_t reserve) {
    const Check require{"QNX_HOST"};

    require(root.is_absolute() && std::filesystem::canonical(root) == root,
            "canonical project root required");
    require(host == "macos" || host == "linux", "published POSIX engine host differs");
    const auto archive = prebuilt.at("sha256").get<std::string>();
    const auto parent = root / ".local/toolchains";
    const auto target = prebuilt_qnx_directory(root, component, host, archive);
    const auto verify = [&](const std::filesystem::path &directory, bool installed) {
        auto ancestor = root;

        for (const auto &part : directory.lexically_relative(root)) {
            require(part != "..", "engine directory escapes root");
            ancestor /= part;
            require(!std::filesystem::is_symlink(std::filesystem::symlink_status(ancestor)),
                    "linked installed engine directory rejected");
        }

        const auto binary = directory / "qemu-system-aarch64";
        require(std::filesystem::is_regular_file(std::filesystem::symlink_status(binary)) &&
                        std::filesystem::hard_link_count(binary) == 1,
                "ordinary installed engine required");
        const auto receipt = read_private_json(directory / "qnx-host.json");
        require(qnx_host_receipt_names(receipt, component) &&
                        receipt.at("executable_sha256") == sha256_file(binary) &&
                        (!installed || receipt.at("archive_sha256") == archive),
                "installed engine differs from receipt or selected archive");

        return receipt;
    };
    const auto result = [&](bool cached) {
        return Json{{"schema", 1},
                    {"ready", true},
                    {"cached", cached},
                    {"executable", (target / "qemu-system-aarch64").string()},
                    {"directory", target.string()},
                    {"version", component.at("version")},
                    {"guest_verified", false}};
    };

    if (std::filesystem::exists(target)) {
        verify(target, true);
        record_local_asset_use(root, archive);

        return result(true);
    }

    ensure_private_directory(parent);
    const auto lock = owner_lock(parent / "qnx-host.lock");
    require(lock->held(), "installation already owned");
    const auto stage = root / ".local/build/tmp" / ("qnx-host-prebuilt-" + random_token());
    struct Stage {
        std::filesystem::path path;

        ~Stage() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } owned{stage};
    extract_prebuilt_qnx_host(root, prebuilt, stage, offline, reserve,
                              host == "macos" ? "macos-arm64" : "linux-x64",
                              component.value("version", std::string{}));
    auto receipt = verify(stage, false);
    std::filesystem::permissions(stage / "qemu-system-aarch64",
                                 std::filesystem::perms::owner_all |
                                         std::filesystem::perms::group_read |
                                         std::filesystem::perms::group_exec,
                                 std::filesystem::perm_options::replace);
    receipt["archive_sha256"] = archive;
    write_private_json(stage / "qnx-host.json", receipt);
    require(!std::filesystem::exists(target), "destination appeared during installation");
    std::filesystem::rename(stage, target);

    return result(false);
}

// The members of the release asset of the installed engine in directory in name order: its regular
// files and the synthetic archive metadata SOURCE-INFO.txt. The installation receipt qnx-host.json
// is left out unless receipt is set. output must not exist yet.
inline std::vector<std::string> qnx_host_asset_names(const std::filesystem::path &directory,
                                                     const std::filesystem::path &output,
                                                     bool receipt) {
    std::vector<std::string> names;

    for (const auto &entry : std::filesystem::recursive_directory_iterator(directory)) {
        if (entry.is_symlink() || (!entry.is_directory() && !entry.is_regular_file())) {
            throw VoyemuError("QNX_HOST", "ordinary engine files required");
        }

        const auto name = entry.path().lexically_relative(directory).generic_string();

        if (name == "SOURCE-INFO.txt") {
            throw VoyemuError("QNX_HOST", "source information is archive metadata");
        }

        if (entry.is_regular_file() && (receipt || name != "qnx-host.json")) {
            names.push_back(name);
        }
    }

    if (names.empty() || std::filesystem::exists(std::filesystem::symlink_status(output))) {
        throw VoyemuError("QNX_HOST", "engine files and a new asset path required");
    }

    names.push_back("SOURCE-INFO.txt");
    std::sort(names.begin(), names.end());

    return names;
}

// Writes the tree of the release asset of the installed engine in directory to the new directory
// output: the members of qnx_host_asset_names. The qnx-host workflow packs it on Linux with the
// ZIP packer src/dev/package/zip.cmake into qnx-host-HOST.zip.
inline void write_qnx_host_tree(const std::filesystem::path &directory,
                                const std::filesystem::path &output, bool receipt,
                                const std::string &host) {
    const auto info = qnx_host_source_info(host);
    const auto names = qnx_host_asset_names(directory, output, receipt);

    std::filesystem::create_directories(output);

    for (const auto &name : names) {
        const auto target = output / std::filesystem::path(name);
        std::filesystem::create_directories(target.parent_path());

        if (name == "SOURCE-INFO.txt") {
            std::ofstream out(target, std::ios::binary);
            out << info;
            out.close();

            if (!out) {
                throw VoyemuError("QNX_HOST", "engine asset write failed");
            }
        } else {
            std::filesystem::copy_file(directory / std::filesystem::path(name), target);
        }
    }
}

// Writes a stored ZIP of the members of qnx_host_asset_names to the new file output in name order
// with a fixed time and no owner, so equal engines give equal archives. Tests and developer
// packaging read it; the published asset is packed from write_qnx_host_tree.
inline void write_qnx_host_asset(const std::filesystem::path &directory,
                                 const std::filesystem::path &output, bool receipt,
                                 const std::string &host) {
    const auto info = qnx_host_source_info(host);
    const auto names = qnx_host_asset_names(directory, output, receipt);
    std::string local, central;
    const auto word = [](std::string &out, std::uint64_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; i++) {
            out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
        }
    };

    for (const auto &name : names) {
        std::string bytes;

        if (name == "SOURCE-INFO.txt") {
            bytes = info;
        } else {
            std::ifstream in(directory / name, std::ios::binary);

            if (!in) {
                throw VoyemuError("QNX_HOST", "engine file unreadable: " + name);
            }

            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }

        std::uint32_t crc = ~0U;

        for (const unsigned char c : bytes) {
            crc ^= c;

            for (unsigned i = 0; i < 8; i++) {
                crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
            }
        }

        crc = ~crc;

        if (local.size() + bytes.size() + name.size() + 30 > 0xffffffffULL) {
            throw VoyemuError("QNX_HOST", "engine asset exceeds 4 GiB");
        }

        // Version 2.0, no flags, stored, 1980-01-01 00:00, then CRC-32 and sizes.
        std::string fields;
        word(fields, 20, 2);
        word(fields, 0, 2);
        word(fields, 0, 2);
        word(fields, 0, 2);
        word(fields, 0x21, 2);
        word(fields, crc, 4);
        word(fields, bytes.size(), 4);
        word(fields, bytes.size(), 4);
        word(fields, name.size(), 2);
        word(fields, 0, 2);
        word(central, 0x02014b50, 4);
        word(central, 20, 2);
        central += fields;
        // No comment, disk 0, no attributes.
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 4);
        word(central, local.size(), 4);
        central += name;
        word(local, 0x04034b50, 4);
        local += fields + name + bytes;
    }

    std::string end;
    word(end, 0x06054b50, 4);
    word(end, 0, 4);
    word(end, names.size(), 2);
    word(end, names.size(), 2);
    word(end, central.size(), 4);
    word(end, local.size(), 4);
    word(end, 0, 2);
    std::ofstream out(output, std::ios::binary);
    out << local << central << end;
    out.close();

    if (!out) {
        throw VoyemuError("QNX_HOST", "engine asset write failed");
    }
}
} // namespace voyemu

#pragma once
#include "check.hpp"
#include "download.hpp"
#include "error.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "os/state_file.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include "zip_archive.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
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

// The host and both full identities select the receipt, not the engine bytes.
inline std::string qnx_host_cache_key(const std::string &component, const std::string &archive,
                                      const std::string &host) {
    const Check require{"QNX_HOST"};

    require(sha256_text(component) && sha256_text(archive) &&
                    (host == "macos" || host == "linux" || host == "windows"),
            "engine cache identity differs");

    return sha256_bytes(Json::array({host, component, archive}).dump());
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
    const auto stamp = checked_tool_stamp(archive, ToolMode::shared_data);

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
    require(checked_tool_stamp(archive, ToolMode::shared_data) == stamp, "engine ZIP changed");
}

inline std::filesystem::path prebuilt_qnx_directory(const std::filesystem::path &root,
                                                    const Json &component, const std::string &host,
                                                    const std::string &archive) {
    return root / ".local/toolchains" /
           ("qnx-host-" + host + "-" +
            qnx_host_cache_key(qnx_host_recipe_identity(component), archive, host));
}

struct QnxHostFiles {
    std::filesystem::path record, engine, archive;
    std::string host, binary, sha;
    Json receipt, files = Json::object(), runtime = Json::object();
    os::StateStamp archive_stamp;
};

inline void verify_qnx_archive(const std::filesystem::path &root, const QnxHostFiles &plan) {
    const Check require{"QNX_HOST"};

    check_tool_address(root, plan.sha, plan.archive);
    require(plan.archive == tool_file(root, plan.sha) &&
                    checked_tool_stamp(plan.archive, ToolMode::shared_data) == plan.archive_stamp,
            "engine ZIP changed");
}

inline std::string qnx_asset_host(const std::string &host) {
    return host == "macos" ? "macos-arm64" : host + "-x64";
}

// Derive every role from the selected ZIP, never from an editable inventory. In particular
// Windows identifies the entire adjacent EXE/DLL closure, not just its executable.
inline QnxHostFiles qnx_host_files(const std::filesystem::path &root, const Json &component,
                                   const std::string &host, const std::string &sha) {
    const Check require{"QNX_HOST"};
    QnxHostFiles plan;
    const bool windows = host == "windows";

    plan.record = prebuilt_qnx_directory(root, component, host, sha);
    plan.host = host;
    plan.sha = sha;
    plan.binary = windows ? "qemu-system-aarch64.exe" : "qemu-system-aarch64";
    plan.archive = tool_file(root, sha);
    check_tool_address(root, sha, plan.archive);
    plan.archive_stamp = checked_tool_stamp(plan.archive, ToolMode::shared_data);
    require(plan.archive_stamp.bytes <= (512ULL << 20), "oversized engine ZIP");
    const auto info = qnx_host_source_info(qnx_asset_host(host));
    require(read_pinned_zip_entry(plan.archive, sha, "SOURCE-INFO.txt", info.size()) == info,
            "engine source information differs");
    std::ifstream stream(plan.archive, std::ios::binary);

    for (const auto &file : zip_layout(plan.archive)) {
        if (file.directory || file.name == "SOURCE-INFO.txt") {
            continue;
        }

        require(!file.symlink && file.bytes && file.bytes <= (256ULL << 20) &&
                        plan.files.size() < 256,
                "bounded ordinary engine members required");
        const auto &name = file.name;

        if (name == "qnx-host.json") {
            require(!windows, "unexpected Windows receipt");
            plan.receipt = Json::parse(read_pinned_zip_entry(plan.archive, sha, name, 128 * 1024));
            continue;
        }

        const auto runtime = name == plan.binary || (windows && name.ends_with(".dll") &&
                                                     name.find('/') == std::string::npos);
        require(runtime || ((name == "COPYING" || name.starts_with("licenses/")) &&
                            file.bytes <= (8ULL << 20)),
                "unknown engine payload");
        const Json spec{{"bytes", file.bytes}, {"sha256", zip_member_sha256(stream, file)}};
        plan.files[name] = spec;

        if (runtime) {
            plan.runtime[name] = spec;
        }
    }

    const auto version = component.at("version").get<std::string>();
    require(!version.empty() && version.size() < 64 &&
                    version.find_first_not_of("0123456789.") == std::string::npos &&
                    plan.runtime.contains(plan.binary),
            "invalid engine version or payload");
    const auto executable = plan.runtime.at(plan.binary).at("sha256").get<std::string>();

    if (windows) {
        const auto &runtime = component.at("verified_runtime");
        const Json capability{{"schema", 1}, {"version", version}, {"engine_sha256", executable}};
        require(runtime.at("files") == plan.files && runtime.at("qnx_file_backend") == capability,
                "Windows file backend or closure differs");
        plan.receipt = {{"schema", 1},
                        {"recipe", component},
                        {"component_sha256", sha256_bytes(component.dump())},
                        {"qnx_file_backend", capability}};
    } else {
        require(qnx_host_receipt_names(plan.receipt, component) && plan.receipt.at("schema") == 1 &&
                        plan.receipt.at("executable_sha256") == executable &&
                        !plan.receipt.contains("archive_sha256"),
                "published engine differs from receipt");
    }

    plan.receipt["archive_sha256"] = sha;
    plan.engine = plan.record.parent_path() /
                  ("qnx-engine-" + host + "-" + version + "-" +
                   (windows ? sha256_bytes(plan.runtime.dump()) : executable));
    verify_qnx_archive(root, plan);

    return plan;
}

inline void qnx_host_folder(const std::filesystem::path &path, std::set<std::string> names) {
    const Check require{"QNX_HOST"};

    require(std::filesystem::canonical(path) == path && os::trusted_directory(path),
            "linked engine folder");

    for (const auto &item : std::filesystem::directory_iterator(path)) {
        const auto member = os::filesystem_call_path(item.path());
        require(names.erase(item.path().filename().string()) == 1 &&
                        std::filesystem::is_regular_file(std::filesystem::symlink_status(member)) &&
                        std::filesystem::hard_link_count(member) == 1,
                "foreign or linked engine file");
    }

    require(names.empty(), "missing engine file");
}

inline std::filesystem::path qnx_host_member(const std::filesystem::path &root,
                                             const QnxHostFiles &plan, const std::string &name) {
    return plan.runtime.contains(name)
                   ? plan.engine / name
                   : tool_file(root, plan.files.at(name).at("sha256").get<std::string>(),
                               ToolFile::license);
}

// Keep the first identity of each member through verification of the entire set.
// Several license names can intentionally select the same content file.
struct QnxToolSet {
    std::map<std::filesystem::path, std::pair<ToolMode, os::StateStamp>> files;

    std::uint64_t capture(const std::filesystem::path &path, ToolMode mode) {
        const auto stamp = checked_tool_stamp(path, mode);
        const auto [at, added] = files.try_emplace(path, mode, stamp);

        if (!added && at->second != std::pair{mode, stamp}) {
            throw VoyemuError("QNX_HOST", "conflicting engine member");
        }

        return stamp.bytes;
    }

    void verify() const {
        for (const auto &[path, entry] : files) {
            if (checked_tool_stamp(path, entry.first) != entry.second) {
                throw VoyemuError("QNX_HOST", "factory input changed");
            }
        }
    }
};

// Before filling an incomplete cache, check every already occupied address. This
// is not sufficient to serve a caller: the complete set must pass below.
inline void check_qnx_members(const std::filesystem::path &root, const QnxHostFiles &plan,
                              QnxToolSet &inputs, bool allow_missing) {
    const Check require{"QNX_HOST"};
    std::set<std::string> runtime;

    verify_qnx_archive(root, plan);
    const bool engine = !allow_missing ||
                        std::filesystem::exists(std::filesystem::symlink_status(plan.engine));

    for (const auto &[name, spec] : plan.files.items()) {
        const auto path = qnx_host_member(root, plan, name);
        auto mode = ToolMode::private_data;

        if (plan.runtime.contains(name)) {
            if (!engine) {
                continue;
            }

            runtime.insert(name);
            mode = plan.host == "windows" ? ToolMode::host_binary : ToolMode::engine;
        } else {
            check_tool_address(root, spec.at("sha256").get<std::string>(), path);

            if (allow_missing && !std::filesystem::exists(std::filesystem::symlink_status(path))) {
                continue;
            }
        }

        require(inputs.capture(path, mode) == spec.at("bytes") &&
                        (mode != ToolMode::engine || os::has_execute_permission(path)) &&
                        spec.at("sha256") == sha256_file(path),
                "engine file changed");
    }

    if (engine) {
        qnx_host_folder(plan.engine, runtime);
    }

    inputs.verify();
    verify_qnx_archive(root, plan);
}

inline void verify_qnx_members(const std::filesystem::path &root, const QnxHostFiles &plan) {
    QnxToolSet inputs;

    check_qnx_members(root, plan, inputs, false);
}

inline std::string verify_qnx_installation(const std::filesystem::path &root,
                                           const QnxHostFiles &plan, QnxToolSet &inputs) {
    const Check require{"QNX_HOST"};
    const auto receipt = plan.record / "qnx-host.json", inventory = plan.record / "files.json";

    qnx_host_folder(plan.record, {"qnx-host.json", "files.json"});
    inputs.capture(receipt, ToolMode::private_data);
    inputs.capture(inventory, ToolMode::private_data);
    const auto bytes = read_private_json_bytes(receipt, 128 * 1024);
    const auto actual = Json::parse(bytes);
    auto expected = plan.receipt;

    if (plan.host == "windows" && qnx_host_receipt_names(actual, expected.at("recipe"))) {
        expected["recipe"] = actual.at("recipe");
        expected["component_sha256"] = actual.at("component_sha256");
    }

    require(actual == expected && read_private_json(inventory, 128 * 1024) == plan.files,
            "engine receipt or inventory differs");
    inputs.capture(plan.archive, ToolMode::shared_data);
    check_qnx_members(root, plan, inputs, false);

    return sha256_bytes(bytes);
}

inline void verify_qnx_installation(const std::filesystem::path &root, const QnxHostFiles &plan) {
    QnxToolSet inputs;

    verify_qnx_installation(root, plan, inputs);
}

// Only the four managed local roles enter a factory binding. Never inspect
// paths from an explicit binding or a previous installation's root here.
inline Json qnx_factory_pins(const QnxHostFiles &plan, const std::filesystem::path &graphics,
                             const std::filesystem::path &angle, const std::string &suffix,
                             const Json &angle_pins, QnxToolSet &inputs) {
    const Check require{"QNX_HOST"};
    const auto qemu = plan.engine / plan.binary;
    Json pins = Json::array();

    for (const auto &tool :
         {qemu, graphics, angle / ("libEGL" + suffix), angle / ("libGLESv2" + suffix)}) {
        const auto mode = tool.parent_path() == angle              ? ToolMode::sdk_library
                          : tool == qemu && plan.host != "windows" ? ToolMode::engine
                                                                   : ToolMode::host_binary;
        const auto size = inputs.capture(tool, mode);
        require(size && size <= (256ULL << 20), "bounded factory tool required");
        const auto digest = sha256_file(tool);

        if (tool.parent_path() == angle) {
            require(angle_pins.at("emulator/lib64/gles_angle/" + tool.filename().string()) ==
                            digest,
                    "factory ANGLE pin differs");
        } else if (tool == qemu) {
            require(plan.runtime.at(plan.binary).at("sha256") == digest, "factory engine differs");
        }

        pins.push_back({{"path", path_utf8(tool)}, {"sha256", digest}});
    }

    inputs.verify();

    return pins;
}

inline Json install_qnx_bundle(const std::filesystem::path &root, const Json &component,
                               const Json &prebuilt, const std::string &host, bool offline,
                               std::uint64_t reserve, const InstallationLocks *held = nullptr) {
    const Check require{"QNX_HOST"};

    require(root.is_absolute() && std::filesystem::canonical(root) == root,
            "canonical project root required");
    const auto sha = prebuilt.at("sha256").get<std::string>();
    const auto target = prebuilt_qnx_directory(root, component, host, sha);

    const auto version = component.at("version").get<std::string>();
    const auto exists = [](const auto &path) {
        return std::filesystem::exists(std::filesystem::symlink_status(path));
    };

    const InstallationLocks lock(root, InstallationLocks::Scope::engine, held);

    const bool cached = exists(target);
    const DownloadPin download{prebuilt.at("url").get<std::string>(),
                               sha,
                               512ULL << 20,
                               DownloadEncoding::raw,
                               {},
                               "qnx_host",
                               version};
    install_pinned_asset(root, download, offline, reserve, {});
    const auto plan = qnx_host_files(root, component, host, sha);

    if (!cached) {
        QnxToolSet inputs;
        check_qnx_members(root, plan, inputs, true);
        struct Stage {
            std::filesystem::path path;

            ~Stage() {
                std::error_code error;
                std::filesystem::remove_all(path, error);
            }
        } stage{tool_stage(root)};

        for (const auto &[name, spec] : plan.files.items()) {
            if (!plan.runtime.contains(name)) {
                const auto bytes = read_pinned_zip_entry(plan.archive, sha, name, 8ULL << 20);
                verify_qnx_archive(root, plan);
                lock.before_publish();
                publish_tool_bytes(root, qnx_host_member(root, plan, name), bytes,
                                   spec.at("sha256").get<std::string>(), &lock);
            }
        }

        if (!exists(plan.engine)) {
            const auto engine = stage.path / "engine";
            ensure_private_directory(engine);
            std::vector<ZipTreeEntry> members;

            for (const auto &[name, spec] : plan.runtime.items()) {
                members.push_back({name, engine / name, spec.at("bytes").get<std::uint64_t>()});
            }

            extract_pinned_zip_tree(plan.archive, sha, members, reserve);

            if (host != "windows" && !os::host_windows) {
                std::filesystem::permissions(engine / plan.binary,
                                             std::filesystem::perms::owner_all |
                                                     std::filesystem::perms::group_read |
                                                     std::filesystem::perms::group_exec);
            }

            auto pending = plan;
            pending.engine = engine;
            verify_qnx_members(root, pending);
            lock.before_publish();
            require(os::rename_exclusive(engine, plan.engine), "engine destination appeared");
        }

        auto pending = plan;
        pending.record = stage.path / "record";
        ensure_private_directory(pending.record);
        write_private_json(pending.record / "qnx-host.json", plan.receipt);
        write_private_json(pending.record / "files.json", plan.files);
        verify_qnx_installation(root, pending, inputs);
        lock.before_publish();
        require(os::rename_exclusive(pending.record, target),
                "engine receipt destination appeared");
    }

    verify_qnx_installation(root, plan);
    lock.verify();
    Json result{{"schema", 1},
                {"ready", true},
                {"cached", cached},
                {"executable", path_utf8(plan.engine / plan.binary)},
                {"directory", path_utf8(target)},
                {"version", version},
                {"guest_verified", false}};

    if (host == "windows") {
        result["qnx_file_backend"] = plan.receipt.at("qnx_file_backend");
    }

    return result;
}

inline Json install_prebuilt_qnx_host(const std::filesystem::path &root, const Json &component,
                                      const Json &prebuilt, const std::string &host, bool offline,
                                      std::uint64_t reserve,
                                      const InstallationLocks *held = nullptr) {
    const Check require{"QNX_HOST"};

    require(host == "macos" || host == "linux", "published POSIX engine host differs");

    return install_qnx_bundle(root, component, prebuilt, host, offline, reserve, held);
}

// Recreate the distribution tree from a verified installation. Preserve original receipt bytes
// from the archive, never the local receipt extended with archive_sha256.
inline void export_qnx_host_tree(const std::filesystem::path &root, const Json &component,
                                 const std::string &host, const std::string &sha,
                                 const std::filesystem::path &output) {
    const Check require{"QNX_HOST"};
    const auto plan = qnx_host_files(root, component, host, sha);

    QnxToolSet inputs;

    verify_qnx_installation(root, plan, inputs);
    require(os::create_private_directory_exclusive(output), "fresh export directory required");

    for (const auto &[name, spec] : plan.files.items()) {
        const auto destination = output / name;
        std::filesystem::create_directories(destination.parent_path());
        require(std::filesystem::copy_file(qnx_host_member(root, plan, name), destination) &&
                        sha256_file(destination) == spec.at("sha256").get<std::string>(),
                "engine export changed");
    }

    for (const auto &name : {"SOURCE-INFO.txt", "qnx-host.json"}) {
        if (host == "windows" && std::string_view(name) == "qnx-host.json") {
            continue;
        }

        const auto data = read_pinned_zip_entry(plan.archive, sha, name, 128 * 1024);
        os::ExclusiveFile file(output / name, false, os::ExclusiveFile::Owner::current_user);
        require(file.open() && file.write(data.data(), data.size()) && file.sync() && file.close(),
                "engine metadata export failed");
    }

    inputs.verify();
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

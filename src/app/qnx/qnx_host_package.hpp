#pragma once
#include "check.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "qnx_host.hpp"
#include "qnx_host_prebuilt.hpp"
#include <set>
#include <sstream>
// The release preparation of a macOS or Linux QNX engine that src/dev/qnx/qnx-host-build.cmake
// built: the checks every host applies to the payload, its installation record, the asset tree and
// the installation check of the packed asset. The qnx-host workflow runs it through `qnx_host_test
// --package` and `--check-asset`; the launcher only installs assets.
namespace voyemu {
// Checks the regular files of payload against the recipe: the engine, the QEMU licenses and the
// notices that the recipe names for each dependency, as licenses/<dependency>-<file name>, nothing
// else.
inline void check_qnx_host_payload_files(const Json &component,
                                         const std::filesystem::path &payload) {
    const Check require{"QNX_HOST"};
    std::set<std::string> actual;

    for (const auto &entry : std::filesystem::recursive_directory_iterator(payload)) {
        require(!entry.is_symlink() && (entry.is_directory() || entry.is_regular_file()),
                "ordinary engine payload files required");

        if (entry.is_regular_file()) {
            require(std::filesystem::hard_link_count(entry.path()) == 1,
                    "linked engine payload file rejected");
            actual.insert(entry.path().lexically_relative(payload).generic_string());
        }
    }

    std::set<std::string> expected{"qemu-system-aarch64", "COPYING", "licenses/LGPL-2.1.txt"};

    for (const auto &[name, dependency] : component.at("dependencies").items()) {
        require(!dependency.at("notices").empty(), "license notice missing: " + name);

        for (const auto &notice : dependency.at("notices")) {
            const auto file = "licenses/" + name + "-" +
                              std::filesystem::path(notice.get<std::string>()).filename().string();
            require(expected.insert(file).second, "license notice name repeated: " + file);
        }
    }

    for (const auto &name : expected) {
        require(actual.contains(name), "engine payload file missing: " + name);
    }

    for (const auto &name : actual) {
        require(expected.contains(name), "unexpected engine payload file: " + name);
    }
}

// Checks the engine of payload on its own host: the recipe version and the shared-RAM file backend
// of the QNX launch, and a runtime closure of system libraries only.
inline void check_qnx_host_engine(const Json &component, const std::string &host,
                                  const std::filesystem::path &payload) {
    const Check require{"QNX_HOST"};
    const auto engine = payload / "qemu-system-aarch64";
    const auto run = [&](const std::filesystem::path &program, std::vector<std::string> arguments) {
        ProcessSpec spec;
        spec.executable = program;
        spec.arguments = std::move(arguments);
        spec.directory = payload;
        spec.output = payload.parent_path() / (payload.filename().string() + ".probe.log");
        const auto result = execute(spec, 120000, 1024 * 1024);
        std::filesystem::remove(spec.output);
        require(!result.timed_out && result.exit_code == 0,
                "engine probe failed: " + program.filename().string());

        return result.output;
    };

    if (host == "linux-x64") {
        std::set<std::string> allowed;

        for (const auto &name : component.at("system_libraries")) {
            allowed.insert(name.get<std::string>());
        }

        for (const auto &name : qnx_host_elf_needed(engine)) {
            require(allowed.contains(name), "non-system runtime dependency rejected: " + name);
        }
    } else {
        run("/usr/bin/codesign", {"--verify", "--strict", engine.string()});
        std::istringstream lines(run("/usr/bin/otool", {"-L", engine.string()}));
        std::string line;
        std::getline(lines, line);

        while (std::getline(lines, line)) {
            const auto first = line.find_first_not_of(" \t");
            require(first != std::string::npos &&
                            (line.substr(first).starts_with("/usr/lib/") ||
                             line.substr(first).starts_with("/System/Library/")),
                    "non-system runtime dependency rejected");
        }
    }

    require(run(engine, {"--version"})
                            .find("QEMU emulator version " +
                                  component.at("version").get<std::string>()) != std::string::npos,
            "engine version differs");
    require(run(engine, {"-object", "help"}).find("memory-backend-file") != std::string::npos,
            "engine file backend missing");
}

// Checks payload, the output of the CMake recipe for host on this host, records its installation
// record qnx-host.json with the recipe and writes the asset tree to the new directory output, which
// the qnx-host workflow packs with the ZIP packer src/dev/package/zip.cmake.
inline void package_qnx_host(const Json &catalog, const std::string &host,
                             const std::filesystem::path &payload,
                             const std::filesystem::path &output) {
    const Check require{"QNX_HOST"};

    require(host == "linux-x64" || host == "macos-arm64", "macOS or Linux engine host required");
    require(os::dependency_host == (host == "linux-x64" ? "linux/x64" : "darwin/arm64"),
            "the engine is checked on its own host");
    require(payload.is_absolute() && output.is_absolute() &&
                    std::filesystem::is_directory(std::filesystem::symlink_status(payload)) &&
                    !std::filesystem::exists(std::filesystem::symlink_status(output)),
            "absolute payload directory and new asset tree path required");
    const auto &component = catalog.at(host == "linux-x64" ? "linux_x64" : "macos_arm64");
    require(!std::filesystem::exists(payload / "qnx-host.json"),
            "payload already has an installation record");
    check_qnx_host_payload_files(component, payload);
    check_qnx_host_engine(component, host, payload);
    write_private_json(payload / "qnx-host.json",
                       {{"schema", 1},
                        {"component_sha256", sha256_bytes(component.dump())},
                        {"executable_sha256", sha256_file(payload / "qemu-system-aarch64")},
                        {"system_only_runtime", true},
                        {"recipe", component},
                        {"guest_verified", false}});
    write_qnx_host_tree(payload, output, true, host);
}

// Installs the packed release asset of host from a scratch project root next to it as deps installs
// a published one, on any host, and returns the SHA-256 of the installed engine.
inline std::string check_qnx_host_asset(const Json &catalog, const std::string &host,
                                        const std::filesystem::path &asset) {
    const Check require{"QNX_HOST"};

    require(host == "linux-x64" || host == "macos-arm64", "macOS or Linux engine host required");
    require(asset.is_absolute() &&
                    std::filesystem::is_regular_file(std::filesystem::symlink_status(asset)),
            "absolute engine asset required");
    const auto &component = catalog.at(host == "linux-x64" ? "linux_x64" : "macos_arm64");
    const auto scratch = asset.parent_path() / (".qnx-host-check-" + random_token());
    struct Scratch {
        std::filesystem::path path;

        ~Scratch() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } owned{scratch};
    const auto cache = pinned_asset_cache(scratch);
    ensure_private_directory(cache);
    const auto sha = sha256_file(asset);
    std::filesystem::copy_file(asset, tool_file(scratch, sha));
    const auto installed = install_prebuilt_qnx_host(
            std::filesystem::canonical(scratch), component,
            {{"url", "https://example.invalid/qnx-host-" + host + ".zip"}, {"sha256", sha}},
            host == "linux-x64" ? "linux" : "macos", true, 0);

    return sha256_file(installed.at("executable").get<std::string>());
}
} // namespace voyemu

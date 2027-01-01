#include "qnx_host_windows_cache.hpp"
#include <optional>

namespace voyemu {
namespace {
std::optional<WindowsFactory> fixture;
} // namespace

// Substitute only the catalog inputs; exercise installation, proof creation and validation.
WindowsFactory WindowsFactory::pinned(const std::filesystem::path &root) {
    if (!fixture || fixture->root != root) {
        throw std::runtime_error("unexpected Windows cluster lookup");
    }

    return *fixture;
}

Json prepare_portable_windows_fixture(const std::filesystem::path &root,
                                      const std::filesystem::path &program) {
    if (!fixture || fixture->root != root) {
        const auto payload = root / "fixture-qnx-payload";
        const auto archive = root / "fixture-qnx.zip";
        ensure_private_directory(payload);
        Json files = Json::object();

        for (const auto *name : {"qemu-system-aarch64.exe", "zlib1.dll"}) {
            const auto file = payload / name;
            write_private_json(file, {{"fixture", name}});
            files[name] = {{"bytes", std::filesystem::file_size(file)},
                           {"sha256", sha256_file(file)}};
        }

        const auto version = qnx_host_catalog().at("windows_file_backend").at("version");
        const Json capability{{"schema", 1},
                              {"version", version},
                              {"engine_sha256", files.at("qemu-system-aarch64.exe").at("sha256")}};
        Json component{{"version", version},
                       {"verified_runtime", {{"files", files}, {"qnx_file_backend", capability}}}};
        write_qnx_host_asset(payload, archive, false, "windows-x64");
        const auto sha = sha256_file(archive);
        const Json pin{{"url", "https://example.invalid/engine.zip"}, {"sha256", sha}};
        const auto sdk = pinned_asset_cache(root) / "native-sdk";
        ensure_private_directory(sdk / "emulator/lib64/gles_angle");
        Json angle = Json::object();

        for (const auto *name : {"libEGL.dll", "libGLESv2.dll"}) {
            const auto member = std::string("emulator/lib64/gles_angle/") + name;
            write_private_json(sdk / member, {{"name", name}});
            angle[member] = sha256_file(sdk / member);
        }

        std::filesystem::copy_file(archive, tool_file(root, sha));
        fixture = WindowsFactory{root, program, std::move(component), pin, std::move(angle)};
    }

    fixture->prepare(QnxEngineMode::Offline, 0);

    return read_private_json(qnx_host_bindings_path(root));
}
} // namespace voyemu

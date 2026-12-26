#include "check.hpp"
#include "error.hpp"
#include "host_payload.hpp"
#include "os/path_encoding.hpp"
#include "owner_lock.hpp"
#include "qnx_host.hpp"
#include "qnx_host_internal.hpp"
#include "qnx_host_prebuilt.hpp"
#include "qnx_host_windows_cache.hpp"
namespace voyemu {
namespace {
constexpr Check require{"QNX_HOST"};
} // namespace

Json install_qnx_host_engine(const std::filesystem::path &root, bool offline,
                             std::uint64_t reserve) {
    const auto &file_backend = qnx_host_catalog().at("windows_file_backend");
    const auto prebuilt = qnx_host_prebuilt_pin("windows_file_backend");

    if (prebuilt.is_null()) {
        throw VoyemuError("QNX_HOST_ASSET_MISSING", qnx_host_asset_missing_reason());
    }

    return install_cached_windows_qnx_host(root, file_backend, reserve, prebuilt, offline);
}

Json qnx_host_binding_view(const std::filesystem::path &, const Json &shared) {
    if (shared.is_object() && shared.contains("windows")) {
        return shared.at("windows");
    }

    return shared;
}

std::string qnx_host_unavailable(const std::filesystem::path &) {
    return qnx_host_asset_missing(qnx_host_prebuilt_pin("windows_file_backend"));
}

Json ensure_qnx_host_bindings(const std::filesystem::path &root, bool offline) {
    const auto file = qnx_host_bindings_path(root);
    auto lock_path = file;

    lock_path += ".factory.lock";
    ensure_private_directory(file.parent_path());
    const auto lock = owner_lock(lock_path);
    require(lock->held(), "factory binding already in preparation");

    if (std::filesystem::exists(file)) {
        const auto section = qnx_host_binding_view(root, read_qnx_host_binding_file(file).document);
        require(section.is_object() && qnx_host_managed_windows_bindings(section),
                "Windows host binding section missing from the shared binding file");

        return section;
    }

    const auto engine = install_qnx_host(root, offline);
    const auto qemu = path_from_utf8(engine.at("executable").get<std::string>());
    const auto graphics = host_program(root),
               angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
    Json pins = Json::array();

    for (const auto &tool : {qemu, graphics, angle / "libEGL.dll", angle / "libGLESv2.dll"}) {
        require(std::filesystem::is_regular_file(std::filesystem::symlink_status(tool)) &&
                        std::filesystem::hard_link_count(tool) == 1,
                "build host worker and run deps before source build");
        pins.push_back({{"path", path_utf8(tool)}, {"sha256", sha256_file(tool)}});
    }

    Json bindings{{"schema", 1},
                  {"qnx_qemu", path_utf8(qemu)},
                  {"graphics", path_utf8(graphics)},
                  {"angle", path_utf8(angle)},
                  {"pins", pins}};

    if (engine.contains("qnx_file_backend")) {
        bindings["qnx_file_backend"] = engine.at("qnx_file_backend");
    }

    require(qnx_host_managed_windows_bindings(bindings), "prepared Windows host binding differs");
    require(!std::filesystem::exists(file), "bindings appeared during preparation");
    write_private_json(file, Json{{"schema", 1}, {"windows", bindings}});

    return bindings;
}
} // namespace voyemu

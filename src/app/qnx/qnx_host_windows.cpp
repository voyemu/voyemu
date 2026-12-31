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
WindowsFactory factory(const std::filesystem::path &root) {
    const auto prebuilt = qnx_host_prebuilt_pin("windows_file_backend");

    if (prebuilt.is_null()) {
        throw VoyemuError("QNX_HOST_ASSET_MISSING", qnx_host_asset_missing_reason());
    }

    return {root, host_program(root), qnx_host_catalog().at("windows_file_backend"), prebuilt,
            embedded_toolchain_manifest()
                    .at("sdk")
                    .at("runtimeFilePins")
                    .at("win32")
                    .at("x64")
                    .at("files")};
}
} // namespace

Json install_qnx_host_engine(const std::filesystem::path &root, bool offline, std::uint64_t reserve,
                             const InstallationLocks *held) {
    const auto &file_backend = qnx_host_catalog().at("windows_file_backend");
    const auto prebuilt = qnx_host_prebuilt_pin("windows_file_backend");

    if (prebuilt.is_null()) {
        throw VoyemuError("QNX_HOST_ASSET_MISSING", qnx_host_asset_missing_reason());
    }

    return install_cached_windows_qnx_host(root, file_backend, reserve, prebuilt, offline, held);
}

Json qnx_host_binding_view(const std::filesystem::path &root, const Json &shared) {
    return factory(root).view(shared);
}

std::string qnx_host_unavailable(const std::filesystem::path &) {
    return qnx_host_asset_missing(qnx_host_prebuilt_pin("windows_file_backend"));
}

Json ensure_qnx_host_bindings(const std::filesystem::path &root, QnxEngineMode mode,
                              const InstallationLocks *held) {
    return factory(root).prepare(mode, 20ULL << 30, held);
}
} // namespace voyemu

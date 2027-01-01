#include "host_payload.hpp"
#include "qnx_host_windows_cache.hpp"

namespace voyemu {
WindowsFactory WindowsFactory::pinned(const std::filesystem::path &root) {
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
} // namespace voyemu

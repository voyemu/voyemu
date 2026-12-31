#include "model.hpp"
#include "os/process.hpp"
#include "process.hpp"
#include "qnx_host.hpp"
#include "toolchain_manifest.hpp"

namespace voyemu {
namespace {
std::filesystem::path catalog_directory;

Json fixture_catalog(const char *name) {
    const auto directory = catalog_directory.empty() ? os::executable_path().parent_path()
                                                     : catalog_directory;

    return read_private_json(directory / name, 1 << 20);
}
} // namespace

// The relocation test runs in the driver, not the copied test launcher.
void use_portability_catalogs(const std::filesystem::path &root) {
    catalog_directory = root;
    (void)qnx_host_catalog();
    (void)embedded_toolchain_manifest();
}

const Json &qnx_host_catalog() {
    static const auto catalog = fixture_catalog("qnx-catalog.json");

    return catalog;
}

const Json &embedded_toolchain_manifest() {
    static const auto manifest = fixture_catalog("toolchain-catalog.json");

    return manifest;
}

std::string native_runtime_file_pin(std::string_view, const std::string &) {
    throw VoyemuError("FIXTURE", "portability fixture does not start Android");
}

std::uint64_t native_runtime_file_bytes(std::string_view, const std::string &) {
    throw VoyemuError("FIXTURE", "portability fixture does not start Android");
}
} // namespace voyemu

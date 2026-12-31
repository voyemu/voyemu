#pragma once
#include "qnx_host.hpp"
namespace voyemu {
// Strict parser for a host binding section: the Windows section passes the same schema,
// engine/ANGLE role and mechanics checks the POSIX factory form applies in its own terms.
bool qnx_host_managed_windows_bindings(const Json &value);

// One consistent read of the shared host binding file: its identity, bytes and their SHA-256
// stayed the same while it was read.
struct QnxHostBindingFile {
    Json identity;
    std::string bytes;
    std::string pin;
    Json document;
};

QnxHostBindingFile read_qnx_host_binding_file(const std::filesystem::path &file);
// Factory transaction for an explicit prebuilt pin. Only the embedded pin selects a CLI engine.
Json prepare_posix_factory(const std::filesystem::path &root, QnxEngineMode mode,
                           const Json &prebuilt, const Json &angle_pins = Json(),
                           const InstallationLocks *held = nullptr);
} // namespace voyemu

#pragma once
#include "download.hpp"
#include "model.hpp"
#include "toolchain_manifest.hpp"
#include <functional>
namespace voyemu {
class InstallationLocks;
struct NativeDependency {
    std::string target, revision;
    DownloadPin pin;
    std::vector<std::string> executables;
};
std::string native_dependency_host();
// The SDK components that deps installs: Platform-Tools, the Emulator and Build-Tools.
std::vector<NativeDependency> native_dependencies(std::string_view host);
// The NDK and the CMake package that SDKs of earlier launchers installed and their receipts name.
// Native guest components are CI-built release assets and the QNX engine comes prebuilt, so deps
// installs neither; an existing SDK keeps them verified until it is reinstalled.
std::vector<NativeDependency> retired_native_dependencies(std::string_view host);
std::vector<NativeDependency> native_runtime_dependencies(std::string_view host);
// SDK identity is its exact component recipes, independent of unrelated toolchain entries.
bool native_dependency_receipt_matches(const Json &receipt, std::string_view host,
                                       const std::vector<NativeDependency> &expected);
// Consumes a separately pinned preparation audit; validates installed runtime bytes only.
enum class RuntimeSdkUse {
    full_audit,
    launch
};
Json verify_native_runtime_dependencies(const std::filesystem::path &sdk, const Json &binding,
                                        const std::vector<NativeDependency> &expected = {},
                                        RuntimeSdkUse use = RuntimeSdkUse::full_audit);
// Read-only audit of the installed SDK. Null indicates a different component recipe.
Json verified_native_sdk_files(const std::filesystem::path &sdk);
Json install_native_dependencies(const std::filesystem::path &root, bool offline = false,
                                 std::uint64_t reserve_bytes = 20ULL << 30,
                                 const InstallationLocks *held = nullptr);
} // namespace voyemu

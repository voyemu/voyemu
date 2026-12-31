#pragma once
#include "download.hpp"
#include "java_preparation.hpp"
#include <functional>
namespace voyemu {
struct JavaPreparationToolchain {
    JavaPreparationRuntime runtime;
    std::filesystem::path sdk, platform;
    std::string platform_sha256;
    Json receipt;
    bool reused = false;
};
// Hashes owned or installed root-owned regular immutable inputs, including shared hard links,
// without modifying them.
std::string java_toolchain_input_sha256(const std::filesystem::path &path,
                                        std::uint64_t maximum = 256ULL << 20,
                                        const std::function<void()> &before_verify = {});
// The cache key of the helper: the javaHelper pin of the launcher and the external library pins.
// Local build-cache inputs only; never published in artifact receipts.
Json java_helper_source_inputs(const std::filesystem::path &root);
// Publishes an already validated helper with its ownership receipt in one directory rename.
void publish_java_helper_directory(const std::filesystem::path &stage,
                                   const std::filesystem::path &destination, const Json &owner,
                                   const std::function<void()> &before_publish = {});
std::filesystem::path java_helper_directory(const std::filesystem::path &root,
                                            const std::string &key);
// Installs the pinned java-helper.zip into .local/toolchains/java-helper-<fingerprint>/, in a
// source checkout as well, and returns that folder. The asset installer install_pinned_asset gets
// the archive and keeps its errors for a missing or unreachable asset. It verifies the real
// artifact and external dependencies. A final cache missing ownership is retained and rejected.
std::filesystem::path install_java_helper(const std::filesystem::path &root, const Json &pin,
                                          bool offline, std::uint64_t reserve,
                                          const DownloadTransport &transport);
// Stops with JAVA_HELPER_ASSET_MISSING when a selected build target needs a helper whose pin does
// not declare profileTargetSchema.
void require_java_helper_target(const Json &helper_pin, bool target);
// Whether the pinned helper checks the platform signing pair against the base certificate.
bool java_helper_checks_signing(const Json &helper_pin);
// Stops with JAVA_HELPER_ASSET_MISSING when the pinned helper does not check the platform signing
// identity.
void require_java_helper_signing(const Json &helper_pin);
// The Java runtime of preparation runs the helper; the Java SDK JARs come from the pinned SDK
// archives and the helper from install_java_helper. offline forbids downloads.
// Native SDK is never installed, copied or modified by this function.
JavaPreparationToolchain ensure_java_preparation_tools(const std::filesystem::path &root,
                                                       bool offline = false,
                                                       std::uint64_t reserve_bytes = 20ULL << 30);
} // namespace voyemu

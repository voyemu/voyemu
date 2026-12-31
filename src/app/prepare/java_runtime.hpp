#pragma once
#include "download.hpp"
#include "model.hpp"
#include <filesystem>
namespace voyemu {
// Home of the pinned JDK of the developer tools of this host, installed or not.
std::filesystem::path java_developer_jdk(const std::filesystem::path &root);
// Installs the Java runtime of this host, pinned in pins (javaRuntime of toolchain.json), into
// .local/toolchains/java-runtime-<sha256>/ and returns its java executable. install_pinned_asset
// provides the CI-built release asset; nothing is linked on this host.
std::filesystem::path install_java_runtime(const std::filesystem::path &root, const Json &pins,
                                           bool offline, std::uint64_t reserve,
                                           const DownloadTransport &transport = {});
} // namespace voyemu

#pragma once
#include "download.hpp"
#include "model.hpp"
#include <functional>
namespace voyemu {
// Builds an owned API28/API30 native component with a pinned NDK clang; never invokes a shell
// or interpreter. Guest libraries named by guestLibs link as stubs that carry only their soname.
Json build_native_component(const std::filesystem::path &source,
                            const std::filesystem::path &compiler,
                            const std::string &compiler_sha256,
                            const std::filesystem::path &destination,
                            std::uint64_t reserve_bytes = 20ULL << 30,
                            std::function<std::uint64_t()> available_space = {},
                            std::string_view guest_abi = "arm64-v8a");
// The source tree of a native component: its directory, or with sourceFiles a fresh copy in work
// that adds each declared file of profiles/common/components, named like an APK component's.
std::filesystem::path native_component_sources(const std::filesystem::path &root,
                                               const std::filesystem::path &component,
                                               const std::filesystem::path &work);
// A native library can declare the ABI of the OEM process that loads it; the one rule of the
// component ABI, which the Java helper receives with each component.
std::string native_component_abi(const Json &definition, std::string_view guest);
// The androidNativeComponents key of a native component output of abi: <profile>/<component> for
// arm64-v8a and <profile>/<component>/x86_64 for x86_64.
std::string native_component_pin(const std::string &profile, const std::string &component,
                                 std::string_view abi);
// The published release asset and its SHA-256 pinned by key in pins (androidNativeComponents of
// toolchain.json); a definition that carries a pin of its own is rejected.
Json native_component_origin(const Json &pins, const std::string &key, const Json &definition);
// Builds native components of public profiles with the pinned NDK clang, resolving each build
// target's recipe and building each component once per output ABI. Returns the asset name and
// SHA-256 by pin key. Asset names replace '/' with '-' and append -<output>.
Json build_native_component_recipe(const std::filesystem::path &root,
                                   const std::filesystem::path &compiler,
                                   const std::string &compiler_sha256,
                                   const std::filesystem::path &output, bool offline);
// Installs the CI-built asset from androidNativeComponents into
// .local/toolchains/android-native-<sha256>.elf and returns a fresh handoff
// receipt in .local/work. When provided, target selects the effective component
// recipe.
std::filesystem::path
install_native_component(const std::filesystem::path &root, const std::string &profile,
                         const std::string &component, const Json &pins, bool offline,
                         const DownloadTransport &transport = {}, std::string_view guest_abi = {},
                         std::string_view target = {});
} // namespace voyemu

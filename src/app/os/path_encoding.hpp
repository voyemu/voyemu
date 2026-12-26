#pragma once
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
namespace voyemu {
// JSON and process arguments carry UTF-8 on Windows. Keep native bytes on
// POSIX.
inline std::filesystem::path path_from_utf8(std::string_view value) {
#ifdef _WIN32
    return std::u8string(value.begin(), value.end());
#else
    return value;
#endif
}

inline std::string path_utf8(const std::filesystem::path &path) {
#ifdef _WIN32
    const auto bytes = path.u8string();

    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
#else
    return path.native();
#endif
}

inline std::filesystem::path environment_path(std::string_view name) {
#ifdef _WIN32
    const auto *value = _wgetenv(std::wstring(name.begin(), name.end()).c_str());
#else
    const auto *value = std::getenv(std::string(name).c_str());
#endif

    return value ? std::filesystem::path(value) : std::filesystem::path{};
}

inline std::string android_inherited_path() {
    return path_utf8(environment_path("PATH"));
}
} // namespace voyemu

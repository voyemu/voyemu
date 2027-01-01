#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace voyemu {
inline std::vector<std::string> qnx_windows_compiler_flags(const std::filesystem::path &root,
                                                           const std::filesystem::path &build,
                                                           const std::filesystem::path &sources,
                                                           std::string_view source_key) {
    std::vector<std::string> flags{
            "-target", "x86_64-windows-gnu", "-UNDEBUG",
            "-s",      "-Wl,-Brepro",        "-ffile-prefix-map=" + root.generic_string() + "=."};
    const auto logical = root / ".local/toolchains/downloads/qnx-host" /
                         ("win-src-" + std::string(source_key.substr(0, 12)));
    // Keep the pre-store __FILE__ spelling without changing source lookup or dependency paths.
    // Zig/Clang matches prefixes literally, before normalizing separators for the Windows target.
    auto map = [&](std::string from, const std::string &to) {
        for (const char separator : {'/', '\\'}) {
            std::replace(from.begin(), from.end(), separator == '/' ? '\\' : '/', separator);

            for (const char boundary : {'/', '\\'}) {
                flags.push_back("-fmacro-prefix-map=" + from + boundary + "=" + to + "/");
            }
        }
    };
    const auto absolute = sources.generic_string(),
               from_root = sources.lexically_relative(root).generic_string(),
               from_build = sources.lexically_relative(build).generic_string();
    const auto logical_root = logical.lexically_relative(root).generic_string(),
               logical_build = logical.lexically_relative(build).generic_string();

    map(absolute, "./" + logical_root);

    // Native argv and a rewritten MSYS response file can spell the drive with different case.
    if (absolute.size() > 1 && absolute[1] == ':') {
        auto alternate = absolute;
        const auto drive = static_cast<unsigned char>(absolute.front());
        alternate.front() = static_cast<char>(std::islower(drive) ? std::toupper(drive)
                                                                  : std::tolower(drive));
        map(alternate, "./" + logical_root);
    }

    map(from_root, logical_root);
    map("./" + from_root, "./" + logical_root);
    map(from_build, logical_build);
    map("./" + from_build, "./" + logical_build);

    return flags;
}
} // namespace voyemu

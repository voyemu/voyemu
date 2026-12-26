#include "portable_runtime.hpp"
#include "process.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "wine_native_backend_windows.hpp"

int main(int argc, char **argv) {
    try {
        if (argc != 2) {
            return 64;
        }

        using namespace voyemu;

        // Only Wine maps drive roots through reparse points; native Windows skips.
        if (!wine_native_host()) {
            return 77;
        }

        const auto root = std::filesystem::path(argv[1]).make_preferred();
        const auto file = root / "tools" / "tool.exe";
        const auto linked = root / "linked" / "tool.exe";
        auto check = [](bool value, const char *message) {
            if (!value) {
                throw std::runtime_error(message);
            }
        };
        auto reparse_directory = [](const std::filesystem::path &path) {
            const auto attributes = GetFileAttributesW(path.c_str());

            return attributes != INVALID_FILE_ATTRIBUTES &&
                   (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                   (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
        };
        check(root.is_absolute() && root.root_name() == "Z:" && reparse_directory(root.root_path()),
              "Wine drive root fixture required");
        check(std::filesystem::canonical(root) == root, "canonical Wine directory required");
        check(reparse_directory(linked.parent_path()), "descendant reparse fixture required");
        std::ofstream(file, std::ios::binary) << "wine native root guard tool\n";
        PortableRuntimeHostBindings host;
        const auto digest = sha256_file(file);
        host.pins[file.string()] = digest;
        host.pins[linked.string()] = digest;
        auto blocked = [&](const std::filesystem::path &path) {
            try {
                verify_portable_host_tool(root, host, path);

                return false;
            } catch (const std::exception &) {
                return true;
            }
        };
        _putenv_s("VOYEMU_WINE_NATIVE_DIAGNOSTIC", "");
        check(verify_portable_host_tool(root, host, file) == digest,
              "Wine mapped drive root rejected");
        check(sha256_file(linked) == digest, "linked tool fixture unreadable or different");
        check(blocked(linked), "descendant reparse accepted");
        _putenv_s("VOYEMU_WINE_NATIVE_DIAGNOSTIC", "private-test");
        check(verify_portable_host_tool(root, host, file) == digest,
              "diagnostic mapped-root rejected");
        check(blocked(linked), "descendant reparse accepted under diagnostic opt-in");
        _putenv_s("VOYEMU_WINE_NATIVE_DIAGNOSTIC", "");
        check(blocked(linked), "descendant reparse accepted under cleared opt-in");
        std::cout
                << "PASS production host-tool guard: Wine drive root accepted, descendant reparse rejected, opt-in irrelevant\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

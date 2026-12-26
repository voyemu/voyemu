#include <windows.h>

#include <shellapi.h>

#include "main_host.hpp"
#include "os/path_encoding.hpp"
#include "wine_native_backend_windows.hpp"
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>
namespace voyemu::cli {
std::optional<int> host_command(int argc, char **argv) {
    if (argc > 1 && std::string_view(argv[1]) == "_wine-native") {
        return voyemu::wine_native_proxy_main(argc - 1, argv + 1);
    }

    return std::nullopt;
}

void ignore_broken_pipe() {}

void restrict_file_modes() {}
} // namespace voyemu::cli

int main() {
    int argc = 0;
    const std::unique_ptr<wchar_t *, decltype(&LocalFree)> wide(
            CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);

    if (!wide) {
        std::cerr << "CLI_ARGUMENT: cannot read Windows command line\n";

        return 1;
    }

    std::vector<std::string> words;
    std::vector<char *> argv;
    try {
        words.reserve(argc);

        for (int i = 0; i < argc; ++i) {
            words.push_back(voyemu::path_utf8(wide.get()[i]));
            argv.push_back(words.back().data());
        }

        argv.push_back(nullptr);
    } catch (const std::exception &) {
        std::cerr << "CLI_ARGUMENT: invalid Windows command line\n";

        return 1;
    }

    return voyemu::cli::dispatch(argc, argv.data());
}

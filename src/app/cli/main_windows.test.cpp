#include "main_host.hpp"
#include <cassert>
#include <string_view>

// Link the real Windows entry point to a probe instead of starting a supervisor.
int voyemu::cli::dispatch(int argc, char **argv) {
    assert(argc == 6 && argv[argc] == nullptr);
    assert(std::string_view(argv[1]) == "_supervise");
    assert(std::string_view(argv[2]) == "--root");
    assert(std::string_view(argv[3]) == "Путь 中文 🚗");
    assert(std::string_view(argv[4]) == "--session");
    assert(std::string_view(argv[5]) == "Путь 中文 🚗/session");

    return 0;
}

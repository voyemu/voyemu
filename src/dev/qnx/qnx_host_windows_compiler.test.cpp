#include "qnx_host_windows_compiler.hpp"
#include <exception>
#include <iostream>

// Export the recipe's actual compiler arguments to the portable preprocessing test, one per line.
int main(int argc, char **argv) try {
    if (argc != 5) {
        return 1;
    }

    for (const auto &flag :
         voyemu::qnx_windows_compiler_flags(argv[1], argv[2], argv[3], argv[4])) {
        std::cout << flag << '\n';
    }
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

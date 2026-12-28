#include "model.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <chrono>
#include <iostream>
#include <thread>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// Removes the test root without throwing. A file another process still holds, such as a scanner on
// a fresh executable, can refuse deletion briefly; what stays after the retries is named.
static std::string remove_root(const std::filesystem::path &root) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::error_code error;

    std::filesystem::remove_all(root, error);

    while (error && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::filesystem::remove_all(root, error);
    }

    if (!error) {
        return {};
    }

    std::string remaining;
    std::error_code walk;

    for (std::filesystem::recursive_directory_iterator entry(root, walk), end;
         !walk && entry != end; entry.increment(walk)) {
        remaining += " " + entry->path().string();
    }

    return error.message() + ";" + remaining;
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "native CLI path required");
        const auto executable = std::filesystem::canonical(argv[1]);
        const auto root = std::filesystem::temp_directory_path() /
                          ("voyemu-root-layout-" + random_token());
        ensure_private_directory(root / "unrelated/.local/machines");
        write_private_json(root / "unrelated/profiles/working-directory-only/profile.json",
                           {{"schema", 1}});
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                try {
                    if (!path.empty()) {
                        (void)remove_root(path);
                    }
                } catch (...) { /* Ignored: the test result does not depend on cleanup. */
                }
            }
        } cleanup{root};
        auto inspect = [&](const std::filesystem::path &binary) {
            ProcessSpec command;
            command.executable = binary;
            command.arguments = {"list", "--lang=en"};
            command.directory = root / "unrelated";
            command.output = root / "list.log";
            const auto result = execute(command, 10000);
            // Console text output ends lines with CRLF on Windows.
            const std::string heading = os::host_windows ? "Profiles\r\n" : "Profiles\n";
            check(result.exit_code == 0 && result.output.starts_with(heading),
                  "read-only list returns human profile names");

            return result.output;
        };
        check(inspect(executable).find("working-directory-only") == std::string::npos,
              "executable uses its own project rather than another project's working directory");
        const auto runtime = root / "runtime";
        ensure_private_directory(runtime / ".local/machines");
        write_private_json(runtime / "profiles/runtime-only/profile.json", {{"schema", 1}});
        const auto copied = runtime / ("voyemu" + std::string(os::executable_suffix));
        check(std::filesystem::copy_file(executable, copied), "owned runtime fixture copy");
        check(inspect(copied).find("runtime-only") != std::string::npos,
              "ready runtime root does not need the native source tree");
        check(!std::filesystem::exists(runtime / ".local/machines/sessions") &&
                      !std::filesystem::exists(root / "unrelated/.local/machines/sessions"),
              "root inspection never creates sessions");
        cleanup.path.clear();
        const auto left = remove_root(root);
        check(left.empty(), ("test root stays: " + left).c_str());
        std::cout << "project-root CLI and standalone runtime root detection passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

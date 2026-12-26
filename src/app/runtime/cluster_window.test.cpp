#include "cluster_window.hpp"
#include "cluster_ui.hpp"
#include "media_view.hpp"
#include "os/process.hpp"
#include <iostream>

using namespace voyemu;

int main(int argc, char **argv) {
    try {
        const Check require{"FIXTURE"};

        // Exercise the child argv and both production parsers, stopping before SDL initialization.
        if (argc > 1 && std::string_view(argv[1]) == "_window") {
            const auto directory = std::filesystem::current_path();
            const auto seed = directory.parent_path() / "machine with spaces";
            require(!media::media_view_arguments(argc - 1, argv + 1),
                    "cluster-only arguments selected multimedia");
            const auto options = cluster::parse_options(argc - 1, argv + 1);
            require(options.endpoint == directory / "control" &&
                            options.frame == directory / "frame.bgra" &&
                            options.assets == seed / "ui/wheel" &&
                            options.fonts == seed / "ui/fonts" &&
                            options.profile == "Synthetic cluster",
                    "cluster window arguments differ");

            return 0;
        }

        require(argc == 2, "scratch directory required");
        const auto root = std::filesystem::canonical(argv[1]) / ("window-" + random_token());
        struct Cleanup {
            std::filesystem::path root;

            ~Cleanup() {
                std::error_code ignored;
                std::filesystem::remove_all(root, ignored);
            }
        } cleanup{root};
        const auto seed = root / "machine with spaces", directory = root / random_token(),
                   endpoint = directory / "control", program = os::executable_path();
        ensure_private_directory(directory);
        ensure_private_directory(seed / "ui/wheel");
        ensure_private_directory(seed / "ui/fonts");
        Json resources;

        for (const auto *name :
             {"ui/wheel/wheel-hotspots.json", "ui/wheel/wheel-left.png", "ui/wheel/wheel-right.png",
              "ui/fonts/primary-regular.ttf", "ui/fonts/primary-medium.ttf",
              "ui/fonts/primary-bold.ttf", "ui/fonts/fallback-regular.ttf",
              "ui/fonts/fallback-medium.ttf", "ui/fonts/fallback-bold.ttf"}) {
            write_private_json(seed / name, {{"fixture", name}});
            resources[name] = {{"file", name},
                               {"bytes", std::filesystem::file_size(seed / name)},
                               {"sha256", sha256_file(seed / name)}};
        }

        write_private_json(seed / "runtime.json", {{"resources", resources}});
        const auto window = [&] {
            return cluster_window_process(program, directory, endpoint, seed, "Synthetic cluster");
        };
        const auto spec = window();
        require(spec.executable == program && spec.arguments.at(0) == "_window",
                "cluster did not invoke the running program in window mode");
        const auto child = execute(spec, 5000);
        require(!child.timed_out && child.exit_code == 0, child.output);
        const std::vector<std::string> unified{"_window",
                                               "--session",
                                               directory.string(),
                                               "--splash",
                                               (seed / "ui/splash.png").string(),
                                               "--state",
                                               (directory / "state.json").string(),
                                               "--endpoint",
                                               endpoint.string(),
                                               "--profile",
                                               "Fixture",
                                               "--assets",
                                               (seed / "ui/wheel").string(),
                                               "--fonts",
                                               (seed / "ui/fonts").string(),
                                               "--with-cluster"};
        std::vector<const char *> args;

        for (const auto &arg : unified) {
            args.push_back(arg.c_str());
        }

        require(media::media_view_arguments(int(args.size()), args.data()) &&
                        media::media_view_options(int(args.size()), args.data()).with_cluster,
                "unified window lost multimedia or the cluster");

        for (const auto *name : {"ui/fonts/fallback-bold.ttf", "ui/wheel/wheel-left.png",
                                 "ui/wheel/wheel-right-light.png"}) {
            write_private_json(seed / name, {{"changed", true}});
            bool rejected = false;
            try {
                (void)window();
            } catch (const VoyemuError &error) {
                rejected = error.code() == "PORTABLE_RESOURCES";
            }

            require(rejected, "unverified window resource accepted");
            write_private_json(seed / name, {{"fixture", name}});
        }

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

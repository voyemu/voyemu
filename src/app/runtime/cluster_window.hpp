#pragma once
#include "cluster_font.hpp"
#include "portable_resources.hpp"
#include "process.hpp"

namespace voyemu {
// Without --session the built-in window reads the cluster frame, not Android displays.
inline ProcessSpec cluster_window_process(const std::filesystem::path &program,
                                          const std::filesystem::path &directory,
                                          const std::filesystem::path &endpoint,
                                          const std::filesystem::path &seed,
                                          const std::string &profile) {
    const auto assets = portable_resource_path(seed, "ui/wheel/wheel-hotspots.json").parent_path();

    for (const auto *side : {"left", "right"}) {
        const auto base = std::string("ui/wheel/wheel-") + side;
        (void)portable_resource_path(seed, base + ".png");
        const auto light = base + "-light.png";

        if (std::filesystem::exists(std::filesystem::symlink_status(seed / light))) {
            (void)portable_resource_path(seed, light);
        }
    }

    for (const auto *role : {"primary", "fallback"}) {
        for (const auto *weight : cluster::ui_font_weights) {
            (void)portable_resource_path(seed,
                                         std::string("ui/fonts/") + role + "-" + weight + ".ttf");
        }
    }

    ProcessSpec spec;
    spec.executable = program;
    spec.directory = directory;
    spec.output = directory / "cluster-ui.log";
    spec.environment["VOYEMU_MEDIA_WINDOW_RECORD"] = (directory / "media-window.json").string();
    spec.arguments = {"_window",
                      "--endpoint",
                      endpoint.string(),
                      "--frame",
                      (directory / "frame.bgra").string(),
                      "--assets",
                      assets.string(),
                      "--fonts",
                      (seed / "ui/fonts").string()};

    if (!profile.empty()) {
        spec.arguments.push_back("--profile");
        spec.arguments.push_back(profile);
    }

    return spec;
}
} // namespace voyemu

#pragma once
#include "cli_messages.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/path_encoding.hpp"
#include "process.hpp"
namespace voyemu {
struct MachinePathSelection {
    std::filesystem::path seed;
    std::string profile;
};

struct MachinePathPin {
    os::FileObject object;
    std::string manifest;
    bool operator==(const MachinePathPin &) const = default;
};

inline MachinePathSelection inspect_machine_path(const std::filesystem::path &value,
                                                 MachinePathPin *pin = nullptr) {
    // Inspect the spelling before folding parent components: link/.. need not be its parent.
    const auto spelled = value.is_absolute() ? value : std::filesystem::current_path() / value;
    auto path = spelled.root_path();

    for (const auto &part : spelled.relative_path()) {
        path /= part;
        const auto status = std::filesystem::symlink_status(path);

        if (std::filesystem::is_symlink(status) ||
            (std::filesystem::exists(status) && os::reparse_point(path))) {
            throw cli::LocalizedError("MACHINE_PATH", "error.machine_linked");
        }

        if (!std::filesystem::is_directory(status)) {
            throw cli::LocalizedError("MACHINE_PATH", "error.machine_missing");
        }
    }

    const auto seed = spelled.lexically_normal();

    if (std::filesystem::canonical(spelled) != seed) {
        throw cli::LocalizedError("MACHINE_PATH", "error.machine_missing");
    }

    const auto file = seed / "runtime.json";

    if (std::filesystem::is_symlink(file) || !std::filesystem::is_regular_file(file) ||
        std::filesystem::hard_link_count(file) != 1) {
        throw cli::LocalizedError("MACHINE_PATH", "error.machine_runtime");
    }

    const auto object = pin ? os::owned_file_object(seed, true).object : std::nullopt;
    const auto bytes = pin ? read_private_json_bytes(file, 128 * 1024) : std::string{};
    const auto manifest = pin ? Json::parse(bytes) : read_private_json(file, 128 * 1024);

    if (pin) {
        if (!object || object != os::owned_file_object(seed, true).object) {
            throw cli::LocalizedError("MACHINE_SOURCE", "error.machine_changed",
                                      {{"path", path_utf8(seed)}});
        }

        *pin = {*object, sha256_bytes(bytes)};
    }

    const auto profile = manifest.value("profile", std::string{});

    if (!valid_profile_name(profile) ||
        manifest.value("kind", std::string{}) != "portable-guest-runtime" ||
        manifest.value("schema", 0) != 1) {
        throw cli::LocalizedError("MACHINE_PATH", "error.machine_manifest");
    }

    return {seed, profile};
}

inline std::string machine_path_name(const std::filesystem::path &root,
                                     const MachinePathSelection &selected) {
    (void)root;
    const auto name = path_utf8(selected.seed.filename());

    if (!valid_profile_name(name)) {
        throw cli::LocalizedError("MACHINE_NAME", "error.machine_name");
    }

    return name;
}

inline bool machine_selector_matches(const std::filesystem::path &root,
                                     const MachinePathSelection &selected,
                                     std::string_view selector) {
    return selector == machine_path_name(root, selected) ||
           (selector.empty() && selected.seed == root / "machines" / selected.profile);
}

inline bool machine_session_matches(const std::filesystem::path &root,
                                    const MachinePathSelection &selected, const Json &status) {
    if (status.contains("machine_seed")) {
        return status.at("machine_seed").is_string() &&
               path_from_utf8(status.at("machine_seed").get<std::string>()) == selected.seed;
    }

    return !status.contains("machine") && selected.seed == root / "machines" / selected.profile;
}
} // namespace voyemu

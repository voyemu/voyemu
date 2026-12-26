#pragma once
#include "orphan_guard_posix.hpp"
#include "profile_runtime.hpp"
#include <sys/stat.h>

namespace voyemu::session_detail {
inline void verify_orphan_scope(const OrphanScope &scope, const MachineIdentity &machine,
                                const std::filesystem::path &seed, const std::string &digest,
                                const std::string &ownership) {
    const auto &active = scope.active;

    require_orphan(active.at("schema") == 1 && active.at("profile") == machine.profile);
    const auto &owner = scope.automation;
    const bool bound = !ownership.empty();

    if (!owner.is_null() || bound) {
        // A missing or malformed automation record of the fenced epoch is a refusal, never an
        // exception. A bound caller — an explicit stop or a host refresh — must still own the
        // session; an unbound one only proves the previous epoch's own record consistency.
        static const std::string absent;
        const std::string &token = owner.is_object() && owner.contains("ownership_id") &&
                                                   owner["ownership_id"].is_string()
                                           ? owner["ownership_id"].get_ref<const std::string &>()
                                           : absent;
        require_orphan(owner.is_object() && owner.contains("schema") && owner["schema"] == 1 &&
                       owner.contains("profile") && owner["profile"] == machine.profile &&
                       owner.contains("session_id") &&
                       owner["session_id"] == active.at("session_id") && token.size() == 32 &&
                       token.find_first_not_of("0123456789abcdef") == std::string::npos &&
                       (!bound || owner["ownership_id"] == ownership));
    }

    const auto &selection = scope.selection;
    require_orphan(machine.selected == !selection.is_null());

    if (machine.selected) {
        require_orphan(selection.at("machine") == machine.selector() &&
                       selection.at("seed") == seed.string() &&
                       selection.at("manifest_sha256") == digest);
    }

    const auto &activation = scope.activation;

    // An authoring launch has neither a portable manifest nor an activation.
    if (!machine.selected && activation.is_null() && digest.empty()) {
        return;
    }

    require_orphan(activation.is_object() && activation.at("schema") == 1 &&
                   activation.at("profile") == machine.profile &&
                   activation.value("machine", std::string{}) == machine.selector() &&
                   activation.value("seed", machine.selected ? std::string{} : seed.string()) ==
                           seed.string() &&
                   seed.filename() == machine.name && activation.at("manifest_sha256") == digest);
}

inline OrphanScope read_orphan_scope(const std::filesystem::path &root, const std::string &profile,
                                     const MachineIdentity &machine, const Json &record,
                                     const std::string &ownership,
                                     std::optional<std::filesystem::path> requested_seed) {
    const auto base = native_machine_directory(root, profile, machine);
    const auto id = record.at("session_id").get<std::string>();

    require_orphan(id.size() == 32 &&
                   id.find_first_not_of("0123456789abcdef") == std::string::npos);
    const auto directory = native_session_directory(root, profile, machine, id);
    require_orphan(record.at("directory") == directory.string());
    OrphanScope scope;
    auto pin = [&](const std::filesystem::path &path) {
        struct stat st{};
        require_orphan(std::filesystem::canonical(path) == path && ::lstat(path.c_str(), &st) == 0);
        scope.files.push_back({path.string(), st.st_dev, st.st_ino});
    };
    auto receipt = [&](const std::filesystem::path &path, bool optional = true) -> Json {
        if (optional &&
            std::filesystem::symlink_status(path).type() == std::filesystem::file_type::not_found) {
            return nullptr;
        }

        pin(path);
        auto value = read_private_json(path, path.filename() == "runtime.json" ? 1024 * 1024
                                                                               : 128 * 1024);
        require_orphan(value.is_object());

        return value;
    };
    pin(base / "active");
    pin(directory);
    scope.active = receipt(base / "active" / (profile + ".json"), false);
    require_orphan(scope.active == record);
    scope.automation = receipt(directory / "automation-owner.json");
    scope.selection = receipt(directory / "machine-selection.json");
    scope.activation = receipt(base / "activation.json");
    scope.supervisor = receipt(directory / "session-owner.json", false);
    scope.hosts = receipt(directory / "host-processes.json");
    scope.runtime = receipt(directory / "runtime.json");
    // The CLI supplies its path (empty means the installation's machine). API ownership
    // instead binds the retained selection, which must also match the active configuration.
    auto seed = root / "machines" / machine.name;

    if (requested_seed && !requested_seed->empty()) {
        seed = *requested_seed;
    } else if (!requested_seed && machine.selected) {
        seed = scope.selection.at("seed").get<std::string>();
    }

    std::string digest;
    require_orphan(machine.selected || seed == root / "machines" / profile);

    if (machine.selected || !scope.activation.is_null() ||
        std::filesystem::symlink_status(seed / "runtime.json").type() !=
                std::filesystem::file_type::not_found) {
        pin(seed);
        const auto manifest = receipt(seed / "runtime.json", false);
        require_orphan(manifest.at("profile") == profile && manifest.at("schema") == 1 &&
                       manifest.at("kind") == "portable-guest-runtime");
        digest = sha256_file(seed / "runtime.json");
    }

    verify_orphan_scope(scope, machine, seed, digest, ownership);

    return scope;
}
} // namespace voyemu::session_detail

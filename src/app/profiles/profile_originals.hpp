#pragma once
#include "check.hpp"
#include "error.hpp"
#include "os/fs.hpp"
#include "profile_catalog.hpp"
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
namespace voyemu {
inline void profile_originals_ordinary(const std::filesystem::path &path) {
    for (const auto &at : os::ancestors(path)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
            throw VoyemuError("PROFILE_ORIGINALS_LINK", "linked input rejected");
        }
    }
}

inline bool profile_originals_relative(const std::filesystem::path &relative) {
    return !relative.empty() && !relative.is_absolute() && !relative.has_root_name() &&
           relative.lexically_normal() == relative &&
           relative.generic_string().find('\\') == std::string::npos &&
           relative.generic_string().find(':') == std::string::npos;
}

// A verified read-only originals view of the pinned fetch library of one profile, when the
// operator explicitly selects it with VOYEMU_ORIGINALS_DIR. The operator-selected root is
// canonicalized once before the ordinary-tree checks, so an ancestor link above the kit, such as
// /data, is accepted. Inside that canonical tree nothing is relaxed: the directory must be the
// ordinary payload/originals directory of the same profile with no symbolic links at any level
// below the selected root, and its fetch manifest must declare exactly the
// original paths and pins of the profile definition. All files stay in place; no managed path or
// Storage confinement is widened.
inline std::filesystem::path external_profile_originals_directory(const std::filesystem::path &root,
                                                                  std::string_view profile,
                                                                  const Json *selected = nullptr) {
    const char *configured = std::getenv("VOYEMU_ORIGINALS_DIR");

    if (!configured || !*configured) {
        return {};
    }

    if (!root.is_absolute() || !valid_profile_name(profile)) {
        throw VoyemuError("PROFILE_ORIGINALS_ARGUMENT", "absolute root and valid profile required");
    }

    const auto requested = std::filesystem::path(configured);

    if (!requested.is_absolute() || requested.lexically_normal() != requested) {
        throw VoyemuError("PROFILE_ORIGINALS_ARGUMENT",
                          "normalized absolute originals directory required");
    }

    // Resolve the operator-selected root once: the canonical directory keeps its exact
    // payload/originals shape, and the ordinary checks below then cover the canonical tree
    // itself, not the ancestors above it.
    std::error_code resolved;
    const auto external = std::filesystem::canonical(requested, resolved);

    if (resolved) {
        throw VoyemuError("PROFILE_ORIGINALS_MISSING", "fetch originals directory missing");
    }

    if (external.filename() != "originals" || external.parent_path().filename() != "payload" ||
        external.parent_path().parent_path().filename() != std::string(profile)) {
        throw VoyemuError("PROFILE_ORIGINALS_PATH",
                          "exact payload originals directory of the selected profile required");
    }

    if (!std::filesystem::is_directory(external)) {
        throw VoyemuError("PROFILE_ORIGINALS_MISSING", "fetch originals directory missing");
    }

    profile_originals_ordinary(external);

    const auto fetch_file = external.parent_path().parent_path() / "fetch.json";
    profile_originals_ordinary(fetch_file);

    if (!std::filesystem::is_regular_file(fetch_file)) {
        throw VoyemuError("PROFILE_ORIGINALS_MISSING", "fetch manifest missing");
    }

    const auto fetch = read_private_json(fetch_file, 4 << 20);
    const auto definition_file = root / "profiles" / std::string(profile) / "profile.json";
    profile_originals_ordinary(definition_file);

    if (!std::filesystem::is_regular_file(definition_file)) {
        throw VoyemuError("PROFILE_ORIGINALS_MISSING", "profile definition missing");
    }

    const auto definition = read_private_json(definition_file, 1 << 20);

    if (fetch.value("schema", 0) != 1 || fetch.value("profile", std::string{}) != profile ||
        fetch.value("format", std::string{}) != "voyemu-prepared-profile" ||
        !fetch.contains("files") || !fetch.at("files").is_array() ||
        fetch.at("files").size() > 4096 || !definition.contains("original") ||
        !definition.at("original").is_object() || definition.at("original").size() > 4096 ||
        (selected && selected->contains("id") && selected->at("id") != profile)) {
        throw VoyemuError("PROFILE_ORIGINALS_MANIFEST",
                          "matching prepared-profile fetch manifest required");
    }

    if (selected) {
        // Only the authoring recipe can add derived pins. Never subtract a list supplied by
        // the caller or the kit: it could hide an owner input or substitute another target.
        const Check need{"PROFILE_ORIGINALS_MANIFEST"};
        const auto target = selected->value("target", Json::object());
        auto owner = selected->at("original");
        const bool has_recipe = definition.value("recipe", Json::object()).contains("companion");

        if (target.contains("companion") || target.contains("companionKey") ||
            (has_recipe && selected->contains("target"))) {
            const auto name = target.value("name", std::string{});
            need(has_recipe && !name.empty() && selected->contains("id"),
                 "authoring companion recipe required");
            const auto resolved = authoring_profile(root, profile, name);
            need(target == resolved.at("target") && owner == resolved.at("original"),
                 "selected companion or output pins differ from target");

            for (const auto &file : resolved.at("target").at("companion").at("files").items()) {
                owner.erase(file.key());
            }
        }

        need(owner == definition.at("original"), "selected owner inputs differ from profile");
    }

    struct Expected {
        std::string sha;
        bool bytes = false;
        std::uint64_t size = 0;
    };
    std::map<std::string, Expected> expected;
    std::map<std::string, std::pair<std::string, std::uint64_t>> fetched;

    const auto confined = [](const std::string &name) {
        const std::filesystem::path path(name);

        // A leading '..' survives lexical normalization. Check each part before joining paths.
        if (!profile_originals_relative(path) || path.has_root_directory() ||
            *path.begin() == ".." || path == "." || !path.has_filename() ||
            name.find('\0') != std::string::npos || name != path.generic_string()) {
            throw VoyemuError("PROFILE_ORIGINALS_PATH", "confined fetch original required");
        }

        return path;
    };

    for (const auto &item : definition.at("original")) {
        const auto relative = confined(item.at("file").get<std::string>());
        const auto check = [&](const std::filesystem::path &path, const std::string &sha) {
            const auto text = path.generic_string();

            if (!profile_originals_relative(path) || !sha256_text(sha) ||
                !expected.emplace(text, Expected{sha}).second) {
                throw VoyemuError("PROFILE_ORIGINALS_MANIFEST",
                                  "exact profile original pins required");
            }
        };

        if (item.value("type", std::string("file")) == "tree") {
            if (!item.at("sha256").is_object() || item.at("sha256").empty()) {
                throw VoyemuError("PROFILE_ORIGINALS_MANIFEST", "tree original pins required");
            }

            for (auto at = item.at("sha256").begin(); at != item.at("sha256").end(); ++at) {
                check(relative / confined(at.key()), at.value().get<std::string>());
            }
        } else {
            check(relative, item.at("sha256").get<std::string>());

            if (item.contains("bytes")) {
                auto &entry = expected.at(relative.generic_string());
                entry.bytes = true;
                entry.size = item.at("bytes").get<std::uint64_t>();
            }
        }
    }

    for (const auto &file : fetch.at("files")) {
        if (!file.is_object() || !file.contains("path") || !file.at("path").is_string() ||
            !file.contains("sha256") || !file.at("sha256").is_string() || !file.contains("bytes") ||
            !file.at("bytes").is_number_unsigned()) {
            throw VoyemuError("PROFILE_ORIGINALS_MANIFEST", "bounded fetch entry required");
        }

        const std::string path = file.at("path").get<std::string>();

        if (!path.starts_with("originals/")) {
            continue;
        }

        const auto relative = confined(path.substr(std::string_view("originals/").size()));
        const std::string sha = file.at("sha256").get<std::string>();
        const auto bytes = file.at("bytes").get<std::uint64_t>();

        if (!sha256_text(sha) || file.value("role", std::string{}) != "android-original" ||
            !fetched.emplace(relative.generic_string(), std::pair{sha, bytes}).second) {
            throw VoyemuError("PROFILE_ORIGINALS_MANIFEST",
                              "unique pinned fetch original required");
        }
    }

    if (fetched.size() != expected.size()) {
        throw VoyemuError("PROFILE_ORIGINALS_MANIFEST",
                          "fetch manifest originals differ from profile");
    }

    for (const auto &[relative, pin] : expected) {
        const auto found = fetched.find(relative);
        const auto input = external / relative;
        profile_originals_ordinary(input);

        if (!std::filesystem::is_regular_file(input)) {
            throw VoyemuError("PROFILE_ORIGINALS_MISSING", "fetch original missing: " + relative);
        }

        if (found == fetched.end() || found->second.first != pin.sha ||
            found->second.second != std::filesystem::file_size(input) ||
            (pin.bytes && found->second.second != pin.size)) {
            throw VoyemuError("PROFILE_ORIGINALS_MANIFEST",
                              "fetch manifest pin differs from profile original: " + relative);
        }
    }

    return external;
}

// Require the fetch inputs reached by the install plan, including those behind built outputs.
void validate_external_original_coverage(const std::filesystem::path &root,
                                         std::string_view profile_name, const Json &profile,
                                         const Json &artifacts);

// Only the directory returned by external_profile_originals_directory for this profile is trusted.
void validate_external_original_artifact(const std::filesystem::path &root,
                                         const std::filesystem::path &originals,
                                         const Json &profile, const std::string &reference,
                                         const Json &artifact);

inline std::filesystem::path profile_originals_directory(const std::filesystem::path &root,
                                                         std::string_view profile) {
    if (const auto external = external_profile_originals_directory(root, profile);
        !external.empty()) {
        return external;
    }

    if (!root.is_absolute() || !valid_profile_name(profile)) {
        throw VoyemuError("PROFILE_ORIGINALS_ARGUMENT", "absolute root and valid profile required");
    }

    const auto own = root / ".local/profiles" / std::string(profile) / "originals";
    profile_originals_ordinary(own);

    if (std::filesystem::exists(own)) {
        return own;
    }

    const auto file = root / "profiles" / std::string(profile) / "profile.json";
    profile_originals_ordinary(file);

    if (!std::filesystem::is_regular_file(file)) {
        return own;
    }

    const auto definition = read_private_json(file, 1 << 20);

    if (!definition.contains("capture") || !definition.at("capture").is_object() ||
        !definition.at("capture").contains("referenceProfile")) {
        return own;
    }

    const auto reference = runtime_profile_reference(definition, profile);

    if (!valid_profile_name(reference)) {
        throw VoyemuError("PROFILE_ORIGINALS_REFERENCE", "valid explicit reference required");
    }

    if (reference == profile) {
        return own;
    }

    const auto reference_file = root / "profiles" / reference / "profile.json";
    profile_originals_ordinary(reference_file);
    const auto source_definition = read_private_json(reference_file, 1 << 20);

    if (!definition.contains("original") ||
        definition.at("original") != source_definition.at("original")) {
        throw VoyemuError("PROFILE_ORIGINALS_REFERENCE", "original declarations differ");
    }

    const auto source = root / ".local/profiles" / reference / "originals";
    profile_originals_ordinary(source);
    const auto require_file = [&](const std::filesystem::path &relative) {
        if (!profile_originals_relative(relative)) {
            throw VoyemuError("PROFILE_ORIGINALS_PATH", "confined relative original required");
        }

        const auto input = source / relative;
        profile_originals_ordinary(input);

        if (!std::filesystem::is_regular_file(input)) {
            throw VoyemuError("PROFILE_ORIGINALS_MISSING", "fetch reference originals first");
        }
    };

    for (const auto &item : definition.at("original")) {
        const std::filesystem::path relative = item.at("file").get<std::string>();

        if (item.value("type", std::string("file")) == "tree") {
            for (auto at = item.at("sha256").begin(); at != item.at("sha256").end(); ++at) {
                require_file(relative / at.key());
            }
        } else {
            require_file(relative);
        }
    }

    return source;
}
} // namespace voyemu

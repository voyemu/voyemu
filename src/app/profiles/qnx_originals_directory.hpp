#pragma once
#include "check.hpp"
#include "error.hpp"
#include "os/fs.hpp"
#include "profile_identity.hpp"
#include "profile_originals.hpp"
#include <map>
#include <set>
#include <stdexcept>
namespace voyemu {
// Whether acquisition.qnxOriginals names exactly the pinned QNX originals of profile-qnx.json that
// the acquisition imports.
inline bool qnx_acquisition_originals_match(const Json &acquisition, const Json &originals) {
    const auto roles = acquisition.is_object() ? acquisition.value("qnxOriginals", Json()) : Json();

    if (!roles.is_array() || roles.empty() || !originals.is_object() ||
        roles.size() != originals.size()) {
        return false;
    }

    std::set<std::string> declared;

    for (const auto &role : roles) {
        if (!role.is_string() || !declared.insert(role.get<std::string>()).second ||
            !originals.contains(role.get<std::string>()) ||
            !originals.at(role.get<std::string>()).is_object() ||
            !sha256_text(originals.at(role.get<std::string>()).value("sha256", std::string{}))) {
            return false;
        }
    }

    return true;
}

inline std::filesystem::path qnx_originals_directory(const std::filesystem::path &root,
                                                     std::string_view profile) {
    const auto ordinary_qnx = [](const std::filesystem::path &path) {
        for (const auto &at : os::ancestors(path)) {
            if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
                throw VoyemuError("QNX_ORIGINALS_LINK", "linked input ancestor rejected");
            }
        }
    };

    if (const auto external = external_profile_originals_directory(root, profile);
        !external.empty()) {
        const auto qnx = external.parent_path() / "qnx";
        ordinary_qnx(qnx);

        if (!std::filesystem::is_directory(qnx)) {
            throw VoyemuError("QNX_ORIGINALS_MISSING", "fetch QNX originals missing");
        }

        const auto own_definition = root / "profiles" / std::string(profile) / "profile-qnx.json";
        ordinary_qnx(own_definition);

        if (!std::filesystem::is_regular_file(own_definition)) {
            throw VoyemuError("QNX_ORIGINALS_PROFILE", "profile QNX definition missing");
        }

        const auto config = read_private_json(own_definition, 128 * 1024);

        if (config.value("schema", 0) != 1 || !config.contains("originals") ||
            !config.at("originals").is_object() || config.at("originals").empty() ||
            config.at("originals").size() > 4096) {
            throw VoyemuError("QNX_ORIGINALS_PROFILE", "pinned QNX originals required");
        }

        const auto fetch_file = external.parent_path().parent_path() / "fetch.json";
        ordinary_qnx(fetch_file);

        if (!std::filesystem::is_regular_file(fetch_file)) {
            throw VoyemuError("QNX_ORIGINALS_MISSING", "fetch manifest missing");
        }

        const auto fetch = read_private_json(fetch_file, 4 << 20);
        std::map<std::string, std::pair<std::string, std::uint64_t>> fetched;

        for (const auto &file : fetch.value("files", Json::array())) {
            if (!file.is_object() || !file.contains("path") || !file.at("path").is_string() ||
                !file.contains("sha256") || !file.at("sha256").is_string() ||
                !file.contains("bytes") || !file.at("bytes").is_number_unsigned()) {
                throw VoyemuError("QNX_ORIGINALS_PROFILE", "bounded fetch manifest entry required");
            }

            const std::string path = file.at("path").get<std::string>();

            if (!path.starts_with("qnx/")) {
                continue;
            }

            const std::string name = path.substr(4);
            const std::filesystem::path relative(name);

            if (name.empty() || relative.filename() != relative || name == "." || name == ".." ||
                file.value("role", std::string{}) != "qnx-original" ||
                !sha256_text(file.at("sha256").get<std::string>()) ||
                !fetched.emplace(name, std::pair{file.at("sha256").get<std::string>(),
                                                 file.at("bytes").get<std::uint64_t>()})
                         .second) {
                throw VoyemuError("QNX_ORIGINALS_PROFILE",
                                  "unique pinned QNX fetch original required");
            }
        }

        if (fetched.size() != config.at("originals").size()) {
            throw VoyemuError("QNX_ORIGINALS_PROFILE", "fetch QNX originals differ from profile");
        }

        for (auto it = config.at("originals").begin(); it != config.at("originals").end(); ++it) {
            if (!it.value().is_object() || it.value().at("file") != it.key() ||
                !it.value().contains("sha256") ||
                !sha256_text(it.value().at("sha256").get<std::string>())) {
                throw VoyemuError("QNX_ORIGINALS_PROFILE", "bounded QNX original pin required");
            }

            const auto found = fetched.find(it.key());

            if (found == fetched.end() ||
                found->second.first != it.value().at("sha256").get<std::string>() ||
                (it.value().contains("bytes") &&
                 found->second.second != it.value().at("bytes").get<std::uint64_t>())) {
                throw VoyemuError("QNX_ORIGINALS_PROFILE", "fetch QNX pin differs from profile");
            }

            const auto input = qnx / it.key();
            ordinary_qnx(input);

            if (!std::filesystem::is_regular_file(input)) {
                throw VoyemuError("QNX_ORIGINALS_MISSING", "fetch QNX original missing");
            }
        }

        return qnx;
    }

    const auto own = root / ".local/profiles" / std::string(profile) / "qnx";

    ordinary_qnx(own);

    if (std::filesystem::exists(own)) {
        return own;
    }

    const auto definition = root / "profiles" / std::string(profile) / "profile.json";

    if (!std::filesystem::is_regular_file(definition)) {
        return own;
    }

    ordinary_qnx(definition);
    const auto data = read_private_json(definition, 1 << 20);

    if (!data.contains("capture") || !data.at("capture").is_object() ||
        !data.at("capture").contains("referenceProfile")) {
        return own;
    }

    const auto reference = runtime_profile_reference(data, profile);

    if (!valid_profile_name(reference)) {
        throw VoyemuError("QNX_ORIGINALS_REFERENCE", "valid explicit reference profile required");
    }

    if (reference == profile) {
        return own;
    }

    const auto source_definition = root / "profiles" / reference / "profile-qnx.json",
               own_definition = definition.parent_path() / "profile-qnx.json";
    ordinary_qnx(source_definition);
    ordinary_qnx(own_definition);
    const auto config = read_private_json(own_definition, 128 * 1024);

    if (config != read_private_json(source_definition, 128 * 1024)) {
        throw VoyemuError("QNX_ORIGINALS_REFERENCE", "QNX definitions differ");
    }

    const auto source = root / ".local/profiles" / reference / "qnx";
    ordinary_qnx(source);

    for (auto it = config.at("originals").begin(); it != config.at("originals").end(); ++it) {
        if (it.value().at("file") != it.key() || it.key().empty() ||
            std::filesystem::path(it.key()).filename() != std::filesystem::path(it.key()) ||
            it.key() == "." || it.key() == "..") {
            throw VoyemuError("QNX_ORIGINALS_REFERENCE", "bounded original role required");
        }

        const auto file = source / it.key();
        ordinary_qnx(file);

        if (!std::filesystem::is_regular_file(file)) {
            throw VoyemuError("QNX_ORIGINALS_REFERENCE_MISSING",
                              "fetch the reference profile originals first");
        }
    }

    return source;
}
} // namespace voyemu

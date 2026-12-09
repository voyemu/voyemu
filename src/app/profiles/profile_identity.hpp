#pragma once
#include "model.hpp"
#include <string>
#include <string_view>

namespace voyemu {
// The platform and board a profile declares in profile.json; behavior follows them, not the id.
enum class ProfilePlatform {
    qinggan09,
    qinggan11,
    passion
};
// "8155" is the Qualcomm SA8155 board, "nxp" the NXP i.MX 8QuadMax board.
enum class ProfileBoard {
    sa8155,
    nxp
};

inline ProfilePlatform profile_platform(const Json &definition) {
    const auto value = definition.is_object() && definition.contains("platform")
                               ? definition.at("platform")
                               : Json();

    if (value == "qinggan09") {
        return ProfilePlatform::qinggan09;
    }

    if (value == "qinggan11") {
        return ProfilePlatform::qinggan11;
    }

    if (value == "passion") {
        return ProfilePlatform::passion;
    }

    throw VoyemuError("PROFILE_INVALID",
                      "profile platform must be qinggan09, qinggan11 or passion");
}

inline ProfileBoard profile_board(const Json &definition) {
    const auto value = definition.is_object() && definition.contains("board")
                               ? definition.at("board")
                               : Json();

    if (value == "8155") {
        return ProfileBoard::sa8155;
    }

    if (value == "nxp") {
        return ProfileBoard::nxp;
    }

    throw VoyemuError("PROFILE_INVALID", "profile board must be 8155 or nxp");
}

// The platform and board of a profile, which scope its recipes.
struct ProfileScope {
    ProfilePlatform platform;
    ProfileBoard board;
    bool operator==(const ProfileScope &) const = default;
};

inline ProfileScope profile_scope(const Json &definition) {
    return {profile_platform(definition), profile_board(definition)};
}

// The resolved profile explicitly declares the automotive audio recipe and its output pins.
inline bool passion_car_audio_requested(const Json &definition) {
    const auto target = definition.value("target", Json::object());

    if (!target.contains("carAudio")) {
        return false;
    }

    const auto abi = target.value("guestAbi", std::string{});

    if (profile_scope(definition) != ProfileScope{ProfilePlatform::passion, ProfileBoard::sa8155} ||
        !target.at("carAudio").is_object() || (abi != "arm64-v8a" && abi != "x86_64") ||
        target.value("preparation", std::string{}) != "sdk") {
        throw VoyemuError("PROFILE_TARGET", "automotive audio requires a supported SDK target");
    }

    return true;
}

// Whether profile.json sets the named boolean of its features object: system_upgrade, an existing
// machine takes a rebuilt Android system in place;
// package_delivery, a qinggan11 profile delivers its Camera and Navi as packages of the machine;
// ui_observer_required, a multimedia machine always carries the UI observer;
// measured_disk_reserve, preparation and the candidate reserve the disk budget measured on the
// pinned system image.
inline bool profile_feature(const Json &definition, std::string_view name) {
    const auto features = definition.is_object() ? definition.value("features", Json::object())
                                                 : Json::object();

    return features.is_object() && features.value(std::string(name), Json(false)) == true;
}

// The name of the profile in human text, such as "Free 7.3.1".
inline std::string profile_title(const Json &definition) {
    if (!definition.is_object() || !definition.contains("title") ||
        !definition.at("title").is_string() || definition.at("title").get<std::string>().empty()) {
        throw VoyemuError("PROFILE_INVALID", "profile title must be a nonempty string");
    }

    return definition.at("title").get<std::string>();
}

// Logical identity owns selection and state; the embedded reference selects guest adapters.
inline std::string runtime_profile_reference(const Json &definition,
                                             std::string_view verified_profile = {}) {
    if (!definition.is_object()) {
        return {};
    }

    const auto id = definition.value("id", std::string(verified_profile));

    if (id.empty() || (!verified_profile.empty() && id != verified_profile)) {
        return {};
    }

    if (!definition.contains("capture") || !definition.at("capture").is_object()) {
        return id;
    }

    const auto &capture = definition.at("capture");

    if (!capture.contains("referenceProfile")) {
        return id;
    }

    if (!capture.contains("profile") || capture.at("profile") != id ||
        !capture.at("referenceProfile").is_string()) {
        return {};
    }

    const auto reference = capture.at("referenceProfile").get<std::string>();

    return reference.empty() ? std::string{} : reference;
}
} // namespace voyemu

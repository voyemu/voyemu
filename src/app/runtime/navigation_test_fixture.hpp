#pragma once
#include "navigation_observation.hpp"

namespace voyemu::navigation_test {
inline const std::string &activity() {
    static const std::string value(media::instrument_activity);

    return value;
}

inline const std::string &window() {
    static const std::string value = "a u0 " + activity() + "}: task=41 surface=abc stack=23 vd=0";

    return value;
}

inline const std::string &windows() {
    static const std::string value =
            "Window #1 Window{a u0 " + activity() +
            "}:\n mDisplayId=9 rootTaskId=41 mSession=Session{b 77:u0a4}\n"
            " mOwnerUid=10004 showForAllUsers=false package=com.baidu.naviauto appop=NONE\n"
            " mHasSurface=true isReadyForDisplay()=true mWindowRemovalAllowed=false\n"
            " mSurface=Surface(name=" +
            activity() + ")/@0xabc\n mDrawState=HAS_DRAWN mLastHidden=false\n";

    return value;
}

inline const std::string &layers() {
    static const std::string value = "+ BufferQueueLayer (" + activity() + "#0)\nlayerStack=  23\n";

    return value;
}

inline const std::string &processes() {
    static const std::string value =
            "owner 77 10004 start_ticks 123\nowner 44 10001 start_ticks 12\n";

    return value;
}

inline std::string displays(std::string size = "2 x 2") {
    const std::string id = "virtual:com.qinggan.canbus.service,10001,Cluster-Navi-Display,0";
    const std::string owner = ", owner com.qinggan.canbus.service (uid 10001), ";
    const auto info = "DisplayInfo{\"Cluster-Navi-Display\", displayId 9, FLAG_PRIVATE, real " +
                      size + ", app 2 x 2, rotation 0, state ON, type VIRTUAL, uniqueId \"" + id +
                      "\", layerStack 23, colorMode 0" + owner + "removeMode 1}\n";

    return "  DisplayDeviceInfo{\"Cluster-Navi-Display\": uniqueId=\"" + id + "\", " + size +
           ", rotation 0, type VIRTUAL, state ON" + owner +
           "FLAG_PRIVATE, FLAG_OWN_CONTENT_ONLY}\n"
           "    mUniqueId=" +
           id +
           "\n    mPrimaryDisplayDevice=Cluster-Navi-Display\n"
           "    mBaseDisplayInfo=" +
           info + "    mOverrideDisplayInfo=" + info;
}

inline Json journal(const std::string &identity, const std::string &request,
                    const std::string &category, std::uint64_t floor = 101,
                    std::uint64_t observation = 7, std::uint64_t event = 2,
                    std::uint64_t publication = 11) {
    const auto obs = " observation=" + std::to_string(observation);
    const auto surface = " surfaceEvent=" + std::to_string(event);
    const auto callback = " callback queued=true category=" + category + " switch=1";

    return Json::array({"event=1 mono_ns=10 0x80" + request + " switch=1 subscribers=2",
                        "event=2 mono_ns=11 open" + identity,
                        "event=3 mono_ns=12" + callback + " sub=1 pid=77 uid=10004",
                        "event=4 mono_ns=13" + callback + " sub=4 pid=44 uid=10001",
                        "event=5 mono_ns=103 txn5" + obs + " ambiguous=true" + identity,
                        "event=6 mono_ns=104 attachment" + obs + " display=9" + surface +
                                " floor_ns=" + std::to_string(floor) + identity,
                        "event=7 mono_ns=105 0x60 submitted=true publication=" +
                                std::to_string(publication) + obs + surface + identity,
                        "event=8 mono_ns=106 txn3 pid=77 state=1"});
}

inline void evidence(Json &history, std::string identity, bool verified,
                     std::string size = "2 x 2") {
    history["navigation_local"] = "local task=41" + identity;
    history["navigation_layers"] = layers();
    auto &e = history["navigation"];
    e["local_after"] = history.at("navigation_local");
    e["layers_after"] = layers();
    e["presentation_after"] = history.at("presentation");
    e["attachment_verified"] = verified;
    e["link_after"] = history.at("link");
    e["samples"] = Json::array();

    for (std::string suffix : {"", "_after"}) {
        e["samples"].push_back({{"probe", "windows" + suffix}, {"value", windows()}});
        e["samples"].push_back({{"probe", "virtual_display" + suffix}, {"value", displays(size)}});
        e["samples"].push_back({{"probe", "processes" + suffix}, {"value", processes()}});
    }

    e["candidate"] = {{"window", window()}, {"layer", activity() + "#0"},
                      {"pid", 77},          {"start_ticks", 123},
                      {"uid", 10004},       {"logical_display", 9}};
}
} // namespace voyemu::navigation_test

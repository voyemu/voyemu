#pragma once
#include "model.hpp"
#include <limits>
#include <sys/types.h>

namespace voyemu::session_detail {
inline void require_orphan(bool condition) {
    if (!condition) {
        throw VoyemuError("SESSION_STOP_IDENTITY_UNKNOWN", "orphan recovery identity not proven");
    }
}

struct OrphanScope {
    Json active, automation, selection, activation, files, supervisor, hosts, runtime;
    bool operator==(const OrphanScope &) const = default;
};

// No partial recovery: an inaccessible receipt is an error from read(), not an absent receipt.
template <class Read, class Execute>
auto with_orphan_scope(const OrphanScope &expected, Read read, Execute execute) {
    require_orphan(read() == expected);

    return execute();
}

void verify_stopped_processes(const std::filesystem::path &directory, const std::string &id,
                              const std::string &endpoint);

enum class ProcessPresence {
    absent,
    present,
    unknown
};

// POSIX launch receipts do not retain a stable process handle. Even an exact birth and argv
// match cannot authorize a later signal by PID. Only proven absence allows resource recovery.
template <class Read, class Execute>
auto with_absent_processes(const Json &owner, const Json &runtime, const Json &hosts, Read read,
                           Execute execute) {
    const auto check = [&](const Json &value, bool optional = false) {
        require_orphan(value.is_number_integer());

        if (optional && value == 0) {
            return;
        }

        require_orphan(value > 1 &&
                       value.get<std::uint64_t>() <=
                               static_cast<std::uint64_t>(std::numeric_limits<pid_t>::max()));
        require_orphan(read(value.get<pid_t>()) == ProcessPresence::absent);
    };

    check(owner.at("creator_pid"));

    for (const auto &host : hosts) {
        check(host.at("pid"));
    }

    check(owner.value("qnx_pid", Json(0)), true);
    check(runtime.value("qnx_pid", Json(0)), true);
    const auto deliveries = runtime.value("deliveries", Json::object());

    for (const auto *key : {"frontend", "qnx", "android"}) {
        const auto delivery = deliveries.value(key, Json::object());
        check(delivery.value("pid", Json(0)), true);

        if (delivery.contains("wrapper")) {
            check(delivery.at("wrapper").at("pid"), true);
        }
    }

    const auto android = runtime.value("android_pid", Json(0));
    check(android, true);

    if (owner.contains("android_processes")) {
        const auto &sdk = owner.at("android_processes");
        require_orphan(sdk.at("phase") == "recorded" &&
                       sdk.value("sdk_pid_namespace", std::string("posix")) == "posix");
        const auto &pid = sdk.at("sdk_pid");
        check(pid);
        check(sdk.value("frontend_pid", Json(0)), true);
        require_orphan(android == 0 || android == pid);

        if (sdk.contains("sdk_identity")) {
            const auto &identity = sdk.at("sdk_identity");
            require_orphan(identity.at("pid") == pid &&
                           identity.at("start") == sdk.at("sdk_start"));
        }
    } else {
        require_orphan(android == 0);
    }

    return execute();
}
} // namespace voyemu::session_detail

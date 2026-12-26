#pragma once
#include "android_adb.hpp"
#include "model.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <algorithm>
#include <cstdlib>
namespace voyemu {
inline void android_session_environment(ProcessSpec &process,
                                        const std::filesystem::path &directory) {
    const auto home = path_utf8(directory / "emulator-home"),
               temporary = path_utf8(directory / "tmp");

    for (const char *name :
         {"HOME", "ANDROID_EMULATOR_HOME", "ANDROID_USER_HOME", "USERPROFILE", "LOCALAPPDATA"}) {
        process.environment[name] = home;
    }

    for (const char *name : {"ANDROID_TMP", "TMPDIR", "TMP", "TEMP", "XDG_RUNTIME_DIR"}) {
        process.environment[name] = temporary;
    }

    if (os::platform_name != "Linux") {
        return;
    }

    // Preserve only the inherited desktop addresses, not its home or SDK discovery root.
    const auto *display = std::getenv("DISPLAY"), *user_home = std::getenv("HOME");
    const auto override_display = process.environment.find("DISPLAY");

    if (display && *display && user_home && *user_home == '/' && !std::getenv("XAUTHORITY") &&
        (override_display == process.environment.end() || override_display->second == display)) {
        process.environment.try_emplace(
                "XAUTHORITY", (std::filesystem::path(user_home) / ".Xauthority").string());
    }

    const auto *wayland = std::getenv("WAYLAND_DISPLAY"), *runtime = std::getenv("XDG_RUNTIME_DIR");

    if (wayland && *wayland && *wayland != '/' && runtime && *runtime == '/' &&
        !std::getenv("WAYLAND_SOCKET") && !process.environment.contains("WAYLAND_SOCKET")) {
        const std::filesystem::path name(wayland);

        if (std::find(name.begin(), name.end(), "..") == name.end()) {
            process.environment.try_emplace("WAYLAND_DISPLAY",
                                            (std::filesystem::path(runtime) / name).string());
        }
    }
}

// Runtime-owned metadata is published by Session after retaining its server.
// Formatting never establishes ownership; callers must fence the retained handle.
inline AndroidOwnedAdb android_adb_binding(const Json &specification) {
    const auto &r = specification.at("owned_adb");

    if (!r.is_object() || r.value("schema", 0) != 1 || r.value("server_pid", std::int64_t{}) < 2) {
        throw VoyemuError("ANDROID_ADB_OWNER", "runtime server binding required");
    }

    return android_owned_adb(specification.at("port").get<unsigned>(),
                             r.at("grpc_port").get<unsigned>(), r.at("owner").get<std::string>(),
                             r.at("server_port").get<unsigned>());
}

inline void android_adb_owner_fence(const Json &specification, const Json &current,
                                    const std::string &owner, ChildProcess &sdk,
                                    ChildProcess &server, std::int64_t expected_pid,
                                    std::uint64_t expected_generation, std::uint64_t generation,
                                    bool require_backend) {
    if (expected_pid != sdk.pid() || expected_generation != generation ||
        specification.at("owned_adb") != current.at("owned_adb")) {
        throw VoyemuError("ANDROID_ADB_OWNER", "SDK generation changed");
    }

    const auto binding = android_adb_binding(specification);

    if (binding.owner != owner || specification.at("owned_adb").at("server_pid") != server.pid() ||
        !server.alive() || !server.owns_tcp_listener(binding.server)) {
        throw VoyemuError("ANDROID_ADB_OWNER", "retained server listener unavailable");
    }

    if (require_backend && (!sdk.alive() || !sdk.owns_tcp_listener(binding.console) ||
                            !sdk.owns_tcp_listener(binding.console + 1))) {
        throw VoyemuError("ANDROID_IDENTITY_NOT_READY", "retained SDK listeners unavailable");
    }
}

inline std::string android_adb_serial(const Json &specification) {
    const auto &binding = specification.at("owned_adb");

    if (binding.value("schema", 0) == 1 && binding.contains("console_port")) {
        const auto port = specification.at("port").get<unsigned>();

        if (port < 5554 || port > 5682 || port % 2 || port == 5562 ||
            binding.at("console_port") != port || binding.at("adbd_port") != port + 1) {
            throw VoyemuError("ANDROID_ADB_OWNER", "direct port binding differs");
        }

        return "emulator-" + std::to_string(port);
    }

    return android_adb_binding(specification).serial();
}

inline ProcessSpec android_adb_process(const Json &specification,
                                       const std::vector<std::string> &command) {
    ProcessSpec process;

    process.executable = path_from_utf8(specification.at("adb").get<std::string>());
    const auto binding = android_adb_binding(specification);
    process.arguments = android_owned_adb_arguments(binding, command, true);
    process.environment = android_owned_adb_environment(binding);

    if (android_adb_trace_enabled(std::getenv("VOYEMU_ANDROID_ADB_TRACE"))) {
        process.environment["ADB_TRACE"] = "";
    }

    return process;
}
} // namespace voyemu

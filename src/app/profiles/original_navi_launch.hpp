#pragma once
#include "original_navi_candidate.hpp"
#include "windows_startup.hpp"
#include <charconv>
#include <sstream>

namespace voyemu::machine_preparation_detail {
inline constexpr std::string_view navi_component =
        "com.baidu.naviauto/com.baidu.naviauto.NaviAutoActivity";
inline constexpr std::string_view navi_short_component = "com.baidu.naviauto/.NaviAutoActivity";

// Do not interpret a changed boot's synthetic rc as the exit code of am.
inline ProcessResult navi_frame(const ProcessResult &result, std::string_view frame,
                                std::string_view nonce, std::string_view boot) {
    const auto parsed = parse_windows_startup_frame(result, frame, nonce, boot);

    if (parsed.boot_changed || parsed.boot_id != boot) {
        throw VoyemuError("ANDROID_IDENTITY_MISMATCH", "Navi boot differs");
    }

    return parsed.result;
}

// Nothing derived from free-form guest text leaves this parser except enums and timings.
inline bool navi_start_status(const ProcessResult &result, Json &report) {
    unsigned statuses = 0, activities = 0;
    const auto &body = result.output;

    report["status"] = "missing";
    report["error"] = body.find("Error:") != std::string::npos;
    report["complete"] = body.ends_with("\nComplete\n");
    report["component"] = "unavailable";
    std::istringstream stream(body);

    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with("Status:")) {
            ++statuses;
            report["status"] = line == "Status: ok"        ? "ok"
                               : line == "Status: timeout" ? "timeout"
                                                           : "other";
        } else if (line.starts_with("Activity:")) {
            ++activities;
            const auto name = line.starts_with("Activity: ") ? line.substr(10) : "";
            report["component"] = name == navi_component || name == navi_short_component ? "match"
                                                                                         : "other";
        } else if (line.starts_with("WaitTime: ") || line.starts_with("TotalTime: ")) {
            const auto value = line.substr(line.find(' ') + 1);
            unsigned ms = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), ms);

            if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
                ms <= 60000) {
                report[line.starts_with("Wait") ? "wait_ms" : "total_ms"] = ms;
            }
        }
    }

    if (activities > 1) {
        report["component"] = "ambiguous";
    }

    if (statuses > 1) {
        report["status"] = "ambiguous";
    }

    for (const auto *reason : {"SecurityException", "Permission Denial", "unable to resolve",
                               "does not exist", "Exception occurred"}) {
        if (body.find(reason) != std::string::npos) {
            report["am_reason"] = reason;
            break;
        }
    }

    return !result.timed_out && result.exit_code == 0 && report.at("status") == "ok" &&
           report.at("error") == false && !report.contains("am_reason") &&
           report.at("complete") == true && report.at("component") == "match";
}

struct NaviAttempt {
    std::string since, prior_pid;
};

// Use microseconds like logcat -v usec. Never interpolate unvalidated guest output.
inline std::int64_t navi_time(std::string_view stamp) {
    const auto dot = stamp.find('.');

    if (dot < 9 || dot > 11 || stamp.size() <= dot + 1 || stamp.size() > dot + 10) {
        return 0;
    }

    std::int64_t value = 0;

    for (std::size_t i = 0; i < std::max(stamp.size(), dot + 7); ++i) {
        if (i == dot) {
            continue;
        }

        const auto c = i < stamp.size() ? stamp[i] : '0';

        if (c < '0' || c > '9') {
            return 0;
        }

        if (i <= dot + 6) {
            value = 10 * value + (c - '0');
        }
    }

    return value;
}

inline NaviAttempt navi_attempt(std::string_view text) {
    const auto end = text.find('\n');

    if (end > 32) {
        return {};
    }

    const std::string line(text.substr(0, end));
    std::smatch match;

    if (!std::regex_match(line, match, std::regex(R"(([0-9.]+) (0|[1-9][0-9]{0,9})\r?)")) ||
        !navi_time(match[1].str())) {
        return {};
    }

    return {match[1].str(), match[2] == "0" ? "" : match[2].str()};
}

// A timeout has no trusted guest rc. Only recover the selector after an exact pre-fence;
// a fresh, fully fenced read on the same boot is still required for every observation.
inline NaviAttempt navi_timeout_attempt(const ProcessResult &result, const std::string &frame,
                                        const std::string &nonce, const std::string &boot) {
    const auto marker = "VOYEMU_STARTUP_" + frame;

    for (const auto *nl : {"\n", "\r\n"}) {
        const auto prefix = marker + ":b1:" + boot + nl + marker + ":n1:" + nonce + nl + marker +
                            ":body" + nl;

        if (result.timed_out && result.output.starts_with(prefix)) {
            return navi_attempt(std::string_view(result.output).substr(prefix.size()));
        }
    }

    return {};
}

inline std::string navi_log_script(const NaviAttempt &attempt) {
    original_navi_need(navi_time(attempt.since) > 0);

    return "echo \"$EPOCHREALTIME\"; set -o pipefail; logcat -d -T " + attempt.since +
           R"sh( -b main -b system -b events -b crash -v threadtime,epoch,usec | grep -E 'am_proc_start|am_proc_bound|am_proc_died|am_crash|Start proc |AndroidRuntime *: Process: |JNI|UnsatisfiedLinkError|dlopen failed|linker|namespace|NativeBridge|avc: denied|EGL|Fatal signal' | head -c 393216)sh";
}

// Only attribute unlabelled messages inside one process generation. A crash/death event
// can identify an early failure retrospectively, but never across a start or PID reuse.
inline Json navi_log_signals(const std::string &body, const NaviAttempt &attempt) {
    std::istringstream input(body);
    std::string line;

    std::getline(input, line);
    const auto since = navi_time(attempt.since), until = navi_time(line);
    original_navi_need(since && until >= since && until - since <= 80000000);
    const std::regex event(
            R"(am_(proc_start|proc_bound|proc_died|crash) *: \[([0-9]+),([1-9][0-9]{0,9}),(?:[0-9]+,)?([^,\]]+)[,\]])");
    const std::regex start(R"(ActivityManager *: Start proc ([1-9][0-9]{0,9}):([^/ ]+)/)");
    const std::regex crash(
            R"(AndroidRuntime *: Process: com\.baidu\.naviauto, PID: ([1-9][0-9]{0,9}))");
    const std::regex package(R"((^|[^[:alnum:]_.])com\.baidu\.naviauto([^[:alnum:]_.:]|$))");
    std::map<std::string, bool> owner;
    std::map<std::string, std::set<std::string>> pending;

    if (!attempt.prior_pid.empty()) {
        owner[attempt.prior_pid] = true;
    }

    Json signals = Json::object();
    auto previous = since;

    while (std::getline(input, line)) {
        std::istringstream row(line);
        std::string stamp, source, tid, priority;

        if (!(row >> stamp >> source >> tid >> priority)) {
            continue;
        }

        const auto time = navi_time(stamp);

        if (!time || time < since || time > until) {
            continue;
        }

        original_navi_need(time >= previous);
        previous = time;
        std::getline(row >> std::ws, line);
        std::smatch m;
        const bool runtime = priority == "E" && std::regex_match(line, m, crash) && m[1] == source;

        if (runtime ||
            (priority == "I" &&
             std::regex_search(line, m, event, std::regex_constants::match_continuous))) {
            const auto pid = runtime ? source : m[3].str();
            const auto kind = runtime ? "runtime" : m[1].str();
            const bool navi = runtime || (m[2] == "0" && m[4] == "com.baidu.naviauto");

            if (navi && kind != "proc_start" && !owner.contains(pid)) {
                for (const auto &signal : pending[pid]) {
                    signals[signal] = true;
                }
            }

            pending.erase(pid);

            if (kind == "proc_start" || !owner.contains(pid) || !navi || kind == "proc_died") {
                owner[pid] = navi && kind != "proc_died";
            }

            if (navi && kind == "crash") {
                signals["am_crash"] = true;
            }

            continue;
        }

        if (priority == "I" &&
            std::regex_search(line, m, start, std::regex_constants::match_continuous)) {
            pending.erase(m[1].str());
            owner[m[1].str()] = m[2] == "com.baidu.naviauto";
            continue;
        }

        const bool named = std::regex_search(line, package);

        for (const auto *signal :
             {"JNI", "UnsatisfiedLinkError", "dlopen failed", "linker", "namespace", "NativeBridge",
              "avc: denied", "EGL", "Fatal signal"}) {
            if (line.find(signal) != std::string::npos) {
                if (named || (owner.contains(source) && owner.at(source))) {
                    signals[signal] = true;
                } else if (!owner.contains(source)) {
                    pending[source].insert(signal);
                }
            }
        }
    }

    return signals;
}

inline Json navi_snapshot(const std::string &body) {
    Json out = Json::object();
    const std::map<std::string, std::vector<std::string>> properties = {
            {"sys.voyemu.early.ready", {"1", "db"}},
            {"init.svc.can-simulator", {"running", "stopped", "restarting", "stopping"}},
            {"ro.product.cpu.abilist",
             {"x86_64,x86,arm64-v8a,armeabi-v7a,armeabi", "x86_64,x86",
              "arm64-v8a,armeabi-v7a,armeabi", "arm64-v8a"}},
            {"ro.product.cpu.abilist64", {"x86_64,arm64-v8a", "x86_64", "arm64-v8a"}},
            {"ro.product.cpu.abilist32", {"x86,armeabi-v7a,armeabi", "x86", "armeabi-v7a,armeabi"}},
            {"ro.dalvik.vm.native.bridge", {"libndk_translation.so", "0"}},
            {"ro.dalvik.vm.isa.arm64", {"x86_64", "arm64"}},
            {"ro.enable.native.bridge.exec", {"1", "0"}},
            {"selinux", {"Enforcing", "Permissive"}},
            {"lib", {"0", "1"}},
            {"path_rc", {"0", "1"}},
            {"resolve_rc", {"0", "1"}},
            {"primaryCpuAbi", {"arm64-v8a", "x86", "x86_64", "null"}},
            {"secondaryCpuAbi", {"arm64-v8a", "x86", "x86_64", "null"}},
            {"codePath", {"/system/priv-app/dueros"}},
            {"legacyNativeLibraryDir",
             {"/system/priv-app/dueros/lib", "/system/priv-app/dueros/lib/arm64"}}};
    std::istringstream input(body);

    for (std::string line; std::getline(input, line);) {
        line.erase(0, line.find_first_not_of(" \t"));
        const auto key = line.substr(0, line.find('='));

        if (properties.contains(key) && line.size() > key.size()) {
            const auto value = line.substr(key.size() + 1);
            const auto &allowed = properties.at(key);
            out[key] = std::ranges::find(allowed, value) != allowed.end() ? value
                       : value.empty()                                    ? "unavailable"
                                                                          : "other";
        } else if (line.starts_with("package:")) {
            out["system_path"] = line.substr(8) == original_navi_target;
        } else if (line == navi_short_component || line == navi_component) {
            out["resolved"] = true;
        } else if (key == "flags" || key == "pkgFlags") {
            out["system"] = line.find(" SYSTEM ") != std::string::npos;
            out["updated"] = line.find("UPDATED_SYSTEM_APP") != std::string::npos;
        } else if (key == "privateFlags") {
            out["privileged"] = line.find("PRIVILEGED") != std::string::npos;
        } else if (line.starts_with("User 0:")) {
            out["installed"] = line.find("installed=true") != std::string::npos;
            out["enabled"] = line.find("enabled=0") != std::string::npos ||
                             line.find("enabled=1") != std::string::npos;
        } else if (line.starts_with("Window #") &&
                   line.find("com.baidu.naviauto/") != std::string::npos) {
            out["window"] = true;
        } else if (line == "No activity found") {
            out["resolved"] = false;
        } else if (line.starts_with("mCurrentFocus=") || line.starts_with("mResumedActivity:")) {
            out[line.starts_with("mCurrent") ? "focused" : "resumed"] =
                    line.find("com.baidu.naviauto/") != std::string::npos;
        } else if (line == "process=other") {
            out["single_process"] = false;
        } else if (line.ends_with(" com.baidu.naviauto")) {
            std::istringstream row(line);
            std::string label, id, name;
            row >> label >> id >> name;

            if (name == "com.baidu.naviauto" &&
                std::regex_match(id, std::regex("[1-9][0-9]{0,9}"))) {
                out["single_process"] = true;
                out["platform_app"] = !original_navi_process_context(line, id).empty();
            }
        }
    }

    return out;
}

// Publish only allowlisted facts from complete, independently fenced reads. Keep earlier
// facts when a later service hangs. The transport enforces one shared five-second deadline.
template <class Run> void navi_observe(Run run, Json &report, const NaviAttempt &attempt) {
    auto &snapshot = report["snapshot"];

    snapshot = Json::object();
    report["partial"] = true;
    bool complete = !report.value("timeout", false);
    const std::string shell = R"sh([ "$(id -u)" = 2000 ] || exit 78; p=com.baidu.naviauto; )sh";
    auto observe = [&](const std::string &command, bool logs = false) {
        try {
            const auto result = run(shell + command, false);

            if (result.timed_out || (result.exit_code != 0 && !logs)) {
                complete = false;

                return;
            }

            if (logs) {
                const bool truncated = result.output.size() >= 393216;
                const auto text = truncated ? result.output.substr(0, result.output.rfind('\n'))
                                            : result.output;
                snapshot["signals"] = navi_log_signals(text, attempt);
                const bool partial = truncated || result.exit_code != 0;
                snapshot["logcat"] = partial ? "partial" : "collected";
                complete = complete && !partial;
            } else {
                snapshot.update(navi_snapshot(result.output));
                complete = complete && result.output.size() != 1024 && result.output.size() < 16384;
            }
        } catch (...) {
            complete = false;
        }
    };
    snapshot["logcat"] = "unavailable";

    if (navi_time(attempt.since)) {
        observe(navi_log_script(attempt), true);
    } else {
        complete = false;
    }

    observe(R"sh(for k in sys.voyemu.early.ready init.svc.can-simulator ro.product.cpu.abilist ro.product.cpu.abilist64 ro.product.cpu.abilist32 ro.dalvik.vm.native.bridge ro.dalvik.vm.isa.arm64 ro.enable.native.bridge.exec; do printf '%s=%s\n' "$k" "$(getprop "$k")"; done; printf 'selinux=%s\n' "$(getenforce)"; test -r /system/priv-app/dueros/lib/arm64 && test -x /system/priv-app/dueros/lib/arm64; echo lib=$?; id=$(pidof "$p"); case "$id" in ''|*[!0-9]*) echo process=other;; *) ps -p "$id" -o LABEL,PID,NAME -w;; esac)sh");
    observe(R"sh(pm path "$p"; echo path_rc=$?)sh");
    observe(R"sh(cmd package resolve-activity --brief --user 0 -n com.baidu.naviauto/com.baidu.naviauto.NaviAutoActivity; echo resolve_rc=$?)sh");
    observe(R"sh(set -o pipefail; dumpsys package "$p" | grep -E 'codePath=|primaryCpuAbi=|secondaryCpuAbi=|legacyNativeLibraryDir=|flags=|Flags=|User 0:' | head -c 16384)sh");
    observe(R"sh(dumpsys window windows | grep -E 'mCurrentFocus=|Window #[0-9]+' | grep -F "$p/" | head -c 1024)sh");
    observe(R"sh(dumpsys activity activities | grep -F 'mResumedActivity:' | grep -F "$p/" | head -c 1024)sh");
    report["partial"] = !complete;
}

// ActivityManager must tie the resumed user-0 record to the same live process as ps.
inline bool navi_resumed(const std::string &body, const std::string &pid) {
    const std::regex record(
            R"((?:\* )?Hist #[0-9]+: ActivityRecord\{([0-9a-f]+) u0 ([^ ]+) t[0-9]+\})");
    const std::regex resumed(
            R"(m?ResumedActivity: ActivityRecord\{([0-9a-f]+) u0 ([^ ]+) t[0-9]+\})");
    const std::regex process("app=ProcessRecord\\{[0-9a-f]+ " + pid +
                             R"(:com\.baidu\.naviauto/(?:u0a[0-9]+|[0-9]+)\})");
    std::string current;
    std::set<std::string> owned, active;
    std::istringstream rows(body);

    for (std::string row; std::getline(rows, row);) {
        if (row.size() > 1024) {
            return false;
        }

        row.erase(0, row.find_first_not_of(" \t"));
        std::smatch match;

        if (row.find("Hist #") != std::string::npos) {
            current.clear();

            if (std::regex_match(row, match, record) &&
                (match[2].str() == navi_short_component || match[2].str() == navi_component)) {
                current = match[1];
            }
        } else if (row.starts_with("app=")) {
            if (!current.empty() && std::regex_match(row, process)) {
                owned.insert(current);
            }

            current.clear();
        } else if (std::regex_match(row, match, resumed) &&
                   (match[2].str() == navi_short_component || match[2].str() == navi_component)) {
            active.insert(match[1]);
        }
    }

    return active.size() == 1 && owned.contains(*active.begin());
}

// The caller provides a quiet, fenced transport. A failed mutation is never retried.
template <class Run>
void navi_launch_once(Run run, Json &checks, Json &report, NaviAttempt &attempt) {
    report["reason"] = "launch_unconfirmed";
    auto result = run(
            R"sh([ "$(id -u)" = 2000 ] || exit 78; p=$(pidof com.baidu.naviauto); case "$p" in ''|*[!0-9]*) p=0;; esac; echo "$EPOCHREALTIME $p"; exec am start -W -n )sh" +
                    std::string(navi_component),
            true);
    attempt = navi_attempt(result.output);
    original_navi_need(!result.timed_out);
    report["guest_rc"] = result.exit_code;
    original_navi_need(!attempt.since.empty());
    result.output.erase(0, result.output.find('\n') + 1);
    original_navi_need(navi_start_status(result, report) && report.at("transport_rc") == 0);
    report["reason"] = "process_unconfirmed";
    report["process"] = "unavailable";
    const auto process = run(
            R"sh([ "$(id -u)" = 2000 ] || exit 78; p=$(pidof com.baidu.naviauto) || exit 1; case "$p" in ''|*[!0-9]*) exit 1;; esac; echo "$p"; set -o pipefail; dumpsys activity -a activities | grep -E 'Hist #|^[[:space:]]*(app=|m?ResumedActivity:)' | head -c 12288 || exit 1; echo PS; ps -p "$p" -o LABEL,PID,NAME -w && [ "$(pidof com.baidu.naviauto)" = "$p" ])sh",
            false);
    const auto end = process.output.find('\n'), split = process.output.find("\nPS\n");
    const auto pid = process.output.substr(0, end);
    report["process"] = "not_single";
    original_navi_need(process.exit_code == 0 && !process.timed_out && end != std::string::npos &&
                       split != std::string::npos && split > end && split - end <= 12288 &&
                       std::regex_match(pid, std::regex("[1-9][0-9]{0,9}")));
    const auto context = original_navi_process_context(process.output.substr(split + 4), pid);
    report["process"] = context.empty() ? "label_unconfirmed" : "platform_app";
    original_navi_need(!context.empty());
    report["reason"] = "activity_unconfirmed";
    original_navi_need(navi_resumed(process.output.substr(end + 1, split - end - 1), pid));
    checks.push_back({{"id", "original-navi-security"},
                      {"passed", true},
                      {"transport_rc", report.at("transport_rc")},
                      {"guest_rc", report.at("guest_rc")},
                      {"component", navi_short_component},
                      {"resumed", true},
                      {"package", "com.baidu.naviauto"},
                      {"policy_seinfo", "platform"},
                      {"policy_seinfo_source", "pinned-mac-policy"},
                      {"process_context", context},
                      {"pid", pid}});
}
} // namespace voyemu::machine_preparation_detail

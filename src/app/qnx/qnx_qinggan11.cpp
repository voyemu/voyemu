#include "qnx_qinggan11.hpp"
#include "check.hpp"
#include "error.hpp"
#include "process.hpp"
#include "qnx_imagefs.hpp"
#include <cctype>
#include <stdexcept>
namespace voyemu {
void validate_qnx_qinggan11_ram_driver(QnxGuestAdapter adapter, std::string_view driver) {
    const auto &spec = qnx_adapter(adapter);

    if (driver.size() != 22165) {
        throw VoyemuError("QNX_QINGGAN11_RAM_DRIVER_SIZE",
                          "OEM image differs from the expected layout");
    }

    // Preserve OEM bytes: this verifies code and relocations without rewriting the loader metadata.
    if (spec.ram_driver_paddr != std::array<std::uint8_t, 2>{} &&
        (static_cast<unsigned char>(driver[201]) != spec.ram_driver_paddr[0] ||
         static_cast<unsigned char>(driver[257]) != spec.ram_driver_paddr[1])) {
        throw VoyemuError("QNX_QINGGAN11_RAM_DRIVER_ADDRESS",
                          "OEM image differs from the expected layout");
    }
}

std::string prepare_qnx_qinggan11_theme_scene(QnxGuestAdapter adapter, std::string_view original) {
    const auto &spec = qnx_adapter(adapter);

    if (original.size() != spec.theme_scene_bytes) {
        throw VoyemuError("QNX_QINGGAN11_THEME_SCENE_SIZE",
                          "OEM image differs from the expected layout");
    }

    std::string output(original);

    for (const auto at : spec.theme_scene_offsets) {
        if (original.substr(at, 4) != std::string_view("\x5f\x4c\x00\x71", 4)) {
            throw VoyemuError("QNX_QINGGAN11_THEME_SCENE_COMPARATOR",
                              "OEM image differs from the expected layout");
        }

        output[at + 1] = static_cast<char>(0xcc);
    }

    if (!spec.theme_scene_sha256.empty() && sha256_bytes(original) != spec.theme_scene_sha256) {
        throw VoyemuError("QNX_QINGGAN11_THEME_SCENE_SHA", "unexpected OEM theme scene ELF");
    }

    return output;
}

std::string prepare_qnx_qinggan11_theme_manager(QnxGuestAdapter adapter,
                                                std::string_view original) {
    // The pinned manager sends to MID 1/2/3/12; MID 12 sets bit 0x20.
    // Require its genuine response too, retaining the OEM transitions and timers.
    const auto &spec = qnx_adapter(adapter);

    if (original.size() != spec.theme_manager_bytes) {
        throw VoyemuError("QNX_QINGGAN11_THEME_MANAGER_SIZE",
                          "OEM image differs from the expected layout");
    }

    std::string output(original);

    for (const auto at : {0x5844, 0x587c, 0x58ec, 0x5924, 0x59b0}) {
        if (original.substr(at, 4) != std::string_view("\x1f\x4c\x00\x71", 4)) {
            throw VoyemuError("QNX_QINGGAN11_THEME_MANAGER_COMPARATOR",
                              "OEM image differs from the expected layout");
        }

        output[at + 1] = static_cast<char>(0xcc);
    }

    if (!spec.theme_manager_sha256.empty() && sha256_bytes(original) != spec.theme_manager_sha256) {
        throw VoyemuError("QNX_QINGGAN11_THEME_MANAGER_SHA", "unexpected OEM theme manager ELF");
    }

    return output;
}

std::string prepare_qnx_qinggan11_runtime(std::string_view source, std::string_view hash) {
    // Free uses the original fractional sleep; project out only the pinned Windows opt-in.
    // A9 startup tracing is observational; retain the accepted Free runtime bytes.
    std::string without_trace(source);
    unsigned trace_lines = 0;

    for (const auto marker :
         {"echo 'QMC WAIT initial_sleep before'\n", "echo 'QMC WAIT initial_sleep after'\n",
          "echo 'QMC WAIT ram_driver before'\n", "echo 'QMC WAIT ram_driver after'\n"}) {
        const auto at = without_trace.find(marker);

        if (at == std::string::npos) {
            continue;
        }

        if (without_trace.find(marker, at + 1) != std::string::npos) {
            throw VoyemuError("QNX_QINGGAN11_RUNTIME_WAIT_TRACE",
                              "OEM image differs from the expected layout");
        }

        without_trace.erase(at, std::string_view(marker).size());
        ++trace_lines;
    }

    if (trace_lines != 0 && trace_lines != 4) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_WAIT_TRACE",
                          "OEM image differs from the expected layout");
    }

    source = without_trace;
    const std::string
            initial_begin = "qm_initial_native_delay() (\n",
            initial_end = "qm_wait_ram_driver() {\n",
            initial_case = R"QNX_INITIAL(case "${VOYEMU_QNX_INITIAL_NATIVE_DELAY-}" in
    '') if ! /bin/sleep 0.01; then echo 'QMC FAIL fractional-sleep-required'; exit 1; fi ;;
    1) if ! qm_initial_native_delay; then echo 'QMC FAIL initial-native-delay'; exit 125; fi ;;
    *) echo 'QMC FAIL initial-delay-mode'; exit 125 ;;
esac
)QNX_INITIAL",
            initial_default =
                    R"QNX_INITIAL(if ! /bin/sleep 0.01; then echo 'QMC FAIL fractional-sleep-required'; exit 1; fi
)QNX_INITIAL";
    const auto initial_at = source.find(initial_begin), initial_after = source.find(initial_end),
               initial_case_at = source.find(initial_case);

    if (initial_at == std::string_view::npos || initial_after == std::string_view::npos ||
        initial_after <= initial_at || initial_case_at == std::string_view::npos ||
        source.find(initial_begin, initial_at + 1) != std::string_view::npos ||
        source.find(initial_end, initial_after + 1) != std::string_view::npos ||
        source.find(initial_case, initial_case_at + 1) != std::string_view::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_INITIAL_DELAY",
                          "OEM image differs from the expected layout");
    }

    std::string selected_source(source);
    selected_source.erase(initial_at, initial_after - initial_at);
    selected_source.replace(selected_source.find(initial_case), initial_case.size(),
                            initial_default);

    for (const auto token :
         {"qm_initial_native_delay", "VOYEMU_QNX_INITIAL_NATIVE_DELAY", "initial-delay10ms-v1"}) {
        if (selected_source.find(token) != std::string::npos) {
            throw VoyemuError("QNX_QINGGAN11_RUNTIME_INITIAL_DELAY",
                              "OEM image differs from the expected layout");
        }
    }

    source = selected_source;
    const std::string marker = "\nqm_source_capture=0\n",
                      old = "2e13e9b8299f882414400969309c501c639314a92f5d0e603806e0f13d37426c";
    const auto at = source.find(marker);

    if (!source.starts_with("#!/proc/boot/bin/ksh\n") || at == std::string_view::npos ||
        source.find(marker, at + 1) != std::string_view::npos || !sha256_text(hash)) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_SOURCE",
                          "OEM image differs from the expected layout");
    }

    const std::string copy = "of=/log/mcd-observer-padded.so bs=16928 count=1";
    const auto copy_at = source.find(copy);

    if (copy_at == std::string_view::npos ||
        source.find(copy, copy_at + 1) != std::string_view::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_OBSERVER_COPY",
                          "OEM image differs from the expected layout");
    }

    unsigned count = 0;

    for (std::size_t p = 0; (p = source.find(old, p)) != std::string_view::npos; p += 64) {
        ++count;
    }

    if (count != 2) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_OBSERVER",
                          "OEM image differs from the expected layout");
    }

    std::string output(source);
    output[at + marker.find('0')] = '1';
    output.replace(copy_at, copy.size(), "of=/log/mcd-observer-padded.so bs=21312 count=1");

    for (std::size_t p = 0; (p = output.find(old, p)) != std::string::npos; p += 64) {
        output.replace(p, 64, hash);
    }

    // Nested IFS utilities mount at /proc/boot; the host sleep remains at /bin.
    constexpr std::array<std::pair<std::string_view, unsigned>, 13> utilities{
            {{"/bin/sleep", 13},
             {"/bin/cat", 9},
             {"/bin/dd", 2},
             {"/bin/grep", 8},
             {"/bin/ls", 8},
             {"/bin/openssl", 3},
             {"/bin/chmod", 1},
             {"/sbin/mkqnx6fs", 1},
             {"/bin/mount", 1},
             {"/bin/mkdir", 4},
             {"/bin/touch", 4},
             {"/bin/ln", 4},
             {"/bin/pps", 1}}};
    auto path_character = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '/' || c == '.' ||
               c == '-';
    };

    for (const auto &[path, expected] : utilities) {
        unsigned found = 0;

        for (std::size_t p = 0; (p = output.find(path, p)) != std::string::npos;) {
            const auto end = p + path.size();

            if ((p && path_character(output[p - 1])) ||
                (end < output.size() && path_character(output[end]))) {
                p = end;
                continue;
            }

            if (path == "/bin/sleep") {
                p = end;
            } else {
                output.insert(p, "/proc/boot");
                p = end + 10;
            }

            ++found;
        }

        if (found != expected) {
            throw VoyemuError("QNX_QINGGAN11_RUNTIME_UTILITY_COUNT",
                              "OEM image differs from the expected layout");
        }
    }

    for (const auto prefix : {"/bin/", "/sbin/"}) {
        for (std::size_t p = 0; (p = output.find(prefix, p)) != std::string::npos; ++p) {
            if (p == 0 || !path_character(output[p - 1])) {
                if (output.substr(p, 10) == "/bin/sleep" &&
                    (p + 10 == output.size() || !path_character(output[p + 10]))) {
                    continue;
                }

                throw VoyemuError("QNX_QINGGAN11_RUNTIME_UTILITY_UNKNOWN",
                                  "OEM image differs from the expected layout");
            }
        }
    }

    if (output.find("/proc/boot/bin/sleep") != std::string::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_HOST_SLEEP",
                          "OEM image differs from the expected layout");
    }

    const std::string launch =
            "/usr/bin/dlt-daemon -c /log/dlt-owned.conf > /log/dlt-ascii.log 2>&1 &";
    const auto launch_at = output.find(launch);

    if (launch_at == std::string::npos || output.find(launch, launch_at + 1) != std::string::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_DLT_LAUNCH",
                          "OEM image differs from the expected layout");
    }

    output.insert(
            launch_at,
            "if [ ! -e /dev/socket ]; then\n    /proc/boot/bin/io-pkt-v6-hc -I -t2 > /log/io-pkt-local.log 2>&1 &\n    qm_socket_provider=$!\n    qm_bounded socket-provider /proc/boot/bin/waitfor /dev/socket 5 || { qm_bounded socket-stderr /proc/boot/bin/dd if=/log/io-pkt-local.log bs=1024 count=8; exit 1; }\nfi\n");
    const std::string dlt = "qm_bounded dlt-ready qm_wait_dlt || exit 1";
    const auto dlt_at = output.find(dlt);

    if (dlt_at == std::string::npos || output.find(dlt, dlt_at + 1) != std::string::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_DLT_MARKER",
                          "OEM image differs from the expected layout");
    }

    output.replace(
            dlt_at, dlt.size(),
            "qm_bounded dlt-ready qm_wait_dlt || { qm_bounded dlt-stderr /proc/boot/bin/dd if=/log/dlt-ascii.log bs=1024 count=8; exit 1; }");
    const std::string network_anchor =
            "/usr/bin/dlt-daemon -c /log/dlt-owned.conf > /log/dlt-ascii.log 2>&1 &";
    const auto network_at = output.find(network_anchor),
               socket_at = output.find(
                       "qm_bounded socket-provider /proc/boot/bin/waitfor /dev/socket 5");

    if (network_at == std::string::npos ||
        output.find(network_anchor, network_at + 1) != std::string::npos ||
        socket_at == std::string::npos || socket_at > network_at ||
        output.find("VOYEMU_QNET_RELAY=") != std::string::npos) {
        throw VoyemuError("QNX_QINGGAN11_RUNTIME_NETWORK",
                          "OEM image differs from the expected layout");
    }

    output.insert(network_at, R"QNET(/usr/sbin/random -t >&2 &
qm_random=$!
qm_bounded random-dev /proc/boot/bin/waitfor /dev/random 5 || exit 1
qm_bounded urandom-dev /proc/boot/bin/waitfor /dev/urandom 5 || exit 1
kill -0 "$qm_random" && [ -c /dev/random ] && [ -c /dev/urandom ] || exit 1
qm_bounded random-ready /proc/boot/bin/openssl rand -out /dev/null 32 || exit 1
qm_bounded net-create /bin/ifconfig tap0 create || exit 1
qm_bounded net-up /bin/ifconfig tap0 172.16.100.22 netmask 255.255.255.0 up || exit 1
VOYEMU_QNET_DIAGNOSTICS=1 VOYEMU_QNET_MOUNT=/proc/boot/bin/mount VOYEMU_QNET_RELAY=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /proc/boot/bin/ls >&2 &
qm_qnet=$!
/usr/sbin/qconn >&2 &
qm_qconn=$!
)QNET");

    return output;
}

namespace {
void startup_check(bool condition) {
    if (!condition) {
        throw VoyemuError("QNX_QINGGAN11_STARTUP", "OEM image differs from the expected layout");
    }
}

// The single occurrence of from in runtime.
std::size_t startup_find(const std::string &runtime, std::string_view from) {
    const auto at = runtime.find(from);

    startup_check(at != std::string::npos && runtime.find(from, at + 1) == std::string::npos);

    return at;
}

void startup_replace(std::string &runtime, std::string_view from, std::string_view to) {
    runtime.replace(startup_find(runtime, from), from.size(), to);
}

// The persistent stage names the root utilities of A9; A11 runs them from its nested IFS.
std::string startup_utilities(std::string fragment) {
    auto path_character = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '/' || c == '.' ||
               c == '-';
    };

    for (const auto path : {"/bin/cat", "/bin/grep", "/bin/ln", "/bin/ls", "/bin/mkdir",
                            "/bin/mount", "/sbin/mkqnx6fs", "/usr/bin/wc"}) {
        const std::string_view name(path);

        for (std::size_t p = 0; (p = fragment.find(name, p)) != std::string::npos;) {
            const auto end = p + name.size();

            if ((p && path_character(fragment[p - 1])) ||
                (end < fragment.size() && path_character(fragment[end]))) {
                p = end;
                continue;
            }

            fragment.insert(p, "/proc/boot");
            p = end + 10;
        }
    }

    for (const auto prefix : {"/bin/", "/sbin/", "/usr/bin/"}) {
        for (std::size_t p = 0; (p = fragment.find(prefix, p)) != std::string::npos; ++p) {
            startup_check((p && path_character(fragment[p - 1])) ||
                          fragment.compare(p, 11, "/bin/sleep ") == 0);
        }
    }

    return fragment;
}
} // namespace

std::string prepare_qnx_qinggan11_startup(std::string_view prepared_runtime,
                                          std::string_view persistent_runtime) {
    std::string runtime(prepared_runtime);
    const std::string persistent(persistent_runtime);
    const std::string
            update_end = "qm_bind_oem_update || { echo 'QSTORE FAIL userdata-update'; exit 1; }\n",
            helpers_begin = "qm_setting_state() {\n", helpers_end = "qm_owner_pid() {\n";
    const auto userdata_end = startup_find(persistent, update_end) + update_end.size(),
               helpers = startup_find(persistent, helpers_begin),
               helpers_stop = startup_find(persistent, helpers_end);

    startup_check(persistent.find('\0') == std::string::npos && userdata_end < helpers &&
                  helpers < helpers_stop &&
                  runtime.find("VOYEMU_QNX_MCU_NV=") == std::string::npos);
    // The userdata disk holds /var, /data and the OEM /update; the root stays read-only.
    startup_replace(runtime, "automount=hd0:/:qnx6:ro,after &\n",
                    "automount=hd0:/:qnx6:ro,after qnx6 sync=optional &\n");
    const auto var_begin = startup_find(runtime, "qm_bounded vardirs "),
               var_end = startup_find(runtime, "/proc/boot/bin/pps -m /var/pps ");
    startup_check(var_begin < var_end);
    runtime.replace(var_begin, var_end - var_begin,
                    startup_utilities(persistent.substr(0, userdata_end) +
                                      "echo 'QSTORE READY root=ro userdata=persistent'\n" +
                                      persistent.substr(helpers, helpers_stop - helpers)));
    // The virtual MCU serves the settings page that it saved in the userdata.
    const std::string rpcd = "QGFX_NATIVE_MCU=1 QGFX_NATIVE_MCU_ASYNC=1 ";
    runtime.insert(startup_find(runtime, rpcd), "VOYEMU_QNX_MCU_NV=1 ");
    // The OEM boot list of the image selects the theme background and the welcome animation.
    const std::string shadow = "qm_bounded monitor-config /proc/boot/bin/ln -sfP "
                               "/log/clsboot/unboot.list /etc/clsboot/unboot.list || exit 1\n";
    runtime.insert(startup_find(runtime, shadow),
                   "qm_units=$(/proc/boot/bin/grep -x '1[56]_[a-z]*' /etc/clsboot/unboot.list)\n");
    // The settings service runs under the observer, which reports its restored settings.
    const std::string
            probe_start =
                    "qm_observer_hash=$(/proc/boot/bin/openssl dgst -sha256 /proc/boot/bin/qditest)\n",
            probe_end = "echo 'QIP OBSERVER IFS-loader-probe-passed'\n",
            setting = "/usr/bin/setting &\nqm_setting=$!\n";
    const auto probe_at = startup_find(runtime, probe_start),
               probe_stop = startup_find(runtime, probe_end) + probe_end.size();
    startup_check(startup_find(runtime, setting) < probe_at && probe_at < probe_stop);
    const auto probe = runtime.substr(probe_at, probe_stop - probe_at);
    runtime.erase(probe_at, probe.size());
    startup_replace(
            runtime, setting,
            probe + "for qm_file in /log/run/setting.pid /log/run/hmimgr.pid /log/run/themmgr.pid; do\n"
                    "[ ! -e \"$qm_file\" ] && [ ! -L \"$qm_file\" ] || exit 1\n"
                    "done\n"
                    "qm_mark=/update/.qfilerecord\n"
                    "qm_mode=$(qm_setting_state \"$qm_mark\" /var/voyemu-mcu/settings.bin) || exit 1\n"
                    "VOYEMU_QNX_SETTING_READY=1 LD_PRELOAD=/proc/boot/bin/qditest /usr/bin/setting 2>/log/setting.log &\n"
                    "qm_setting=$!\n"
                    "qm_bounded setting-ready qm_ready \"$qm_setting\" 30 /log/setting.log \"$qm_mode\" /log/run/setting.pid \"$qm_mark\" || exit 1\n"
                    "echo \"QIP SETTING READY mode=$qm_mode pid=$qm_setting\"\n");
    startup_replace(
            runtime,
            "qm_hmi=$!\n/bin/sleep 3\n/proc/boot/bin/cat /log/hmi-console.log\n"
            "if ! kill -0 \"$qm_hmi\" 2>/dev/null || /proc/boot/bin/grep -q 'FATAL:' "
            "/log/hmi-console.log; then echo 'QIP FAIL hmi-startup'; exit 1; fi\n",
            "qm_hmi=$!\n"
            "qm_bounded hmi-ready qm_ready \"$qm_hmi\" 30 /log/hmi-console.log pid /log/run/hmimgr.pid || { /proc/boot/bin/cat /log/hmi-console.log; exit 1; }\n");
    startup_replace(
            runtime, "echo \"QIP HMI startup-alive=$qm_hmi\"\n",
            "echo \"QIP HMI startup-alive=$qm_hmi\"\n"
            "qm_bounded themmgr-ready qm_ready \"$qm_theme\" 30 /dev/null pid /log/run/themmgr.pid || exit 1\n");
    // The OEM boot table starts the graphics units with this environment and initial argv.
    const std::string environment = " XDG_RUNTIME_DIR=/run/user/0 TMPDIR=/data";

    for (const auto *owner : {"point", "light", "gauge"}) {
        runtime.insert(startup_find(runtime, std::string(" /usr/bin/") + owner + " -config="),
                       environment);
    }

    const std::string background =
            "LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/themebg "
            "-config=/usr/share/theme/application_themebg.cfg &\nqm_background=$!\n";
    const auto background_at = startup_find(runtime, background);
    const auto line = runtime.rfind('\n', background_at) + 1;
    const auto flags = runtime.substr(line, background_at - line);
    startup_check(flags.find_first_of("&;|$") == std::string::npos);
    runtime.replace(
            line, background_at + background.size() - line,
            "case $qm_units in *15_themebg*)\n" + flags +
                    "LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb" + environment +
                    " /usr/bin/themebg -config=/usr/share/theme/application_themebg.cfg &\n"
                    "qm_background=$!;;\nesac\n"
                    "case $qm_units in *16_animation*)\n"
                    "QGFX_MCD_TRACE=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb" +
                    environment +
                    " /usr/bin/animation -config=/usr/share/theme/application_animation.cfg &\n"
                    "qm_animation=$!;;\nesac\n");
    // The A11 runtime replaces the OEM bin/ssplash in place. The startup takes the room of the
    // DLT state, window and IPC listings that follow the first Gauge window; nothing reads them.
    const auto listings = startup_find(runtime, "/proc/boot/bin/grep -E 'Gauge:|ign=");
    const std::string listings_end =
            "qm_bounded ivcd-paths /proc/boot/bin/ls -l /log/ipc/ivcdserver/server.ipc\n";
    const auto listings_stop = startup_find(runtime, listings_end) + listings_end.size();
    startup_check(listings < listings_stop && runtime[listings - 1] == '\n');
    runtime.erase(listings, listings_stop - listings);
    startup_replace(runtime, "for qm_service in \"$qm_background\" \"$qm_point\"",
                    "for qm_service in \"$qm_animation\" \"$qm_background\" \"$qm_point\"");

    return runtime;
}

std::string prepare_qnx_qinggan11_display_config(std::string_view image,
                                                 std::string_view configuration) {
    if (configuration.empty() || configuration.size() > 1119) {
        throw VoyemuError("QNX_QINGGAN11_GRAPHICS_CAPACITY",
                          "OEM image differs from the expected layout");
    }

    const auto unique = rename_qnx_imagefs_duplicate_file(
            image, "lib64/graphics.conf", "lib64/graphics.old",
            "c02066b2f5d7e0dc14d21ad1911baf53fa289d93f2c4a2c60644b3428d81d178");

    return replace_qnx_imagefs_file(
            unique, "lib64/graphics.conf",
            sha256_bytes(read_qnx_imagefs_file(unique, "lib64/graphics.conf")), configuration, 1,
            true);
}
} // namespace voyemu

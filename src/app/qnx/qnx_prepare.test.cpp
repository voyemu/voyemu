#include "qnx_prepare.hpp"
#include "error.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "qnx_guest_build.hpp"
#include "qnx_guest_shell.hpp"
#include "qnx_imagefs.hpp"
#include "qnx_qinggan11.hpp"
#include "qnx_runtime_layout.hpp"
#include <array>
#include <fstream>
#include <functional>
#include <iostream>
#include <tuple>
using namespace voyemu;

namespace {
void requires_error(const auto &action, std::string_view expected) {
    try {
        action();
    } catch (const VoyemuError &error) {
        if (error.code() == expected) {
            return;
        }

        throw;
    }

    throw std::runtime_error("expected rejection: " + std::string(expected));
}

void rc131_persistence(const std::filesystem::path &descriptor) {
    const auto &spec = qnx_adapter("free-11-russian-20251113-rc13.1");
    const auto &rc1 = qnx_adapter("free-11-russian-20260318-rc1");
    const std::string system = "sysla-gpt-ramdisk-v3.img", userdata = "userdata-qnx6.img";
    const Json persistence = {
            {"schema", 1}, {"system_image", system}, {"userdata_image", userdata}};
    const Json initial = {{"eps_calibrationFlag", 1}};
    Json config = {{"schema", 1},
                   {"status", "incomplete"},
                   {"hardware_adapter", spec.name},
                   {"persistence", persistence},
                   {"initial_native_state", initial},
                   {"originals", Json::object()}};

    for (const auto &original : qnx_qinggan11_adapter_originals(spec.adapter)) {
        config["originals"][original.file] = {
                {"file", original.file}, {"bytes", original.bytes}, {"sha256", original.sha256}};
    }

    if (!descriptor.empty()) {
        config = read_private_json(descriptor, 128 * 1024);
    }

    if (config.at("status") != "incomplete" || config.at("hardware_adapter") != spec.name ||
        config.at("initial_native_state") != initial) {
        throw std::runtime_error("rc13.1 pending adapter or simulated fixture differs");
    }

    const std::string profile = "test-rc131-persistence";
    const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                      (profile + "-" + random_token());
    const auto directory = root / "profiles" / profile, output = root / ".local/build/output";
    struct Cleanup {
        std::filesystem::path root;

        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } cleanup{root};
    ensure_private_directory(directory);
    ensure_private_directory(output.parent_path());
    write_private_json(directory / "profile.json", {{"id", profile}});
    const auto preflight = [&](const Json &input, std::string_view expected) {
        write_private_json(directory / "profile-qnx.json", input);
        requires_error(
                [&] {
                    prepare_qnx_qinggan11_images(root, profile, output);
                },
                expected);

        if (std::filesystem::exists(output)) {
            throw std::runtime_error("rc13.1 preparation created output on refusal");
        }
    };

    // The correct contract reaches the original-file check without installing modules.
    preflight(config, "QNX_QINGGAN11_DEVELOPER_ORIGINAL");
    auto bad = config;
    bad.erase("persistence");
    preflight(bad, "QNX_PREPARE_PERSISTENCE_CONTRACT");

    for (const auto &original : qnx_qinggan11_adapter_originals(rc1.adapter)) {
        bad = config;
        bad["originals"][original.file]["sha256"] = original.sha256;
        preflight(bad, "QNX_QINGGAN11_DEVELOPER_ADAPTER");
    }

    const auto receipt = qnx_qinggan11_simulated_initial_state(config.at("initial_native_state"),
                                                               spec.name);
    Json runtime = {{"guest_arch", "aarch64"},
                    {"persistence", config.at("persistence")},
                    {"images", Json::object()},
                    {"simulated_initial_native_state", receipt}};
    qnx_runtime_metadata(runtime, qnx_runtime_layout(spec.name));

    for (const auto &role : qnx_runtime_layout(profile, runtime).images) {
        const auto bytes = role == system ? 1025ULL << 20 : role == userdata ? 32ULL << 20 : 1;
        runtime["images"][role] = {
                {"file", "qnx/" + role}, {"bytes", bytes}, {"sha256", std::string(64, 'a')}};
    }

    const auto layout = qnx_portable_layout(profile, runtime);
    Json forwarded;
    qnx_runtime_launch_metadata(forwarded, layout);
    const auto roles = qnx_image_roles(layout);

    if (layout.adapter != spec.name || roles.size() != 11 || !roles.contains(system) ||
        !roles.contains(userdata) || forwarded.at("persistence") != persistence ||
        forwarded.at("simulated_initial_native_state") != receipt ||
        receipt.at("hardware_adapter") != spec.name || receipt.at("kind") != "simulated-fixture" ||
        receipt.at("fields").at("eps_calibrationFlag") !=
                Json{{"wire_index", 185}, {"start_bit", 465}, {"width", 2}, {"value", 1}}) {
        throw std::runtime_error("rc13.1 portable launch lost a disk role or its simulated state");
    }

    const auto require_bad_layout = [&](const Json &input, std::string_view code = "QNX_LAYOUT") {
        requires_error(
                [&] {
                    qnx_portable_layout(profile, input);
                },
                code);
    };
    auto swapped = persistence, aliased = persistence, extra = persistence, missing = persistence,
         wrong_version = persistence;
    swapped["system_image"] = userdata;
    swapped["userdata_image"] = system;
    aliased["userdata_image"] = system;
    extra["third_image"] = "third.img";
    missing.erase("userdata_image");
    wrong_version["schema"] = 2;

    for (const auto &invalid : {Json(), missing, swapped, aliased, extra, wrong_version}) {
        bad = config;
        bad["persistence"] = invalid;
        preflight(bad, "QNX_PREPARE_PERSISTENCE_CONTRACT");
        bad = runtime;
        bad["persistence"] = invalid;
        require_bad_layout(bad);
    }

    bad = runtime;
    bad.erase("persistence");
    require_bad_layout(bad);

    for (const auto &role : {system, userdata}) {
        bad = runtime;
        bad["images"].erase(role);
        require_bad_layout(bad);
    }

    bad = runtime;
    bad["images"][userdata]["file"] = bad["images"][system]["file"];
    require_bad_layout(bad);
    bad = runtime;
    bad["simulated_initial_native_state"] = qnx_qinggan11_simulated_initial_state(initial,
                                                                                  rc1.name);
    require_bad_layout(bad);
    bad = runtime;
    bad["simulated_initial_native_state"]["fields"]["eps_calibrationFlag"]["width"] = 1;
    require_bad_layout(bad);
    bad["simulated_initial_native_state"]["fields"]["eps_calibrationFlag"]["value"] = 4;
    require_bad_layout(bad, "QNX_QINGGAN11_INITIAL_STATE");
    std::cout << "rc13.1 source preflight, portable roles and simulated initial state passed\n";
}

void rc1_persistence(const std::filesystem::path &descriptor) {
    const auto &adapter = qnx_adapter("free-11-russian-20260318-rc1");
    const Json persistence = {{"schema", 1},
                              {"system_image", "sysla-gpt-ramdisk-v3.img"},
                              {"userdata_image", "userdata-qnx6.img"}};
    Json config = {{"schema", 1},
                   {"status", "incomplete"},
                   {"hardware_adapter", adapter.name},
                   {"persistence", persistence},
                   {"originals", Json::object()}};

    for (const auto &pin : qnx_qinggan11_adapter_originals(adapter.adapter)) {
        config["originals"][pin.file] = {
                {"file", pin.file}, {"bytes", pin.bytes}, {"sha256", pin.sha256}};
    }

    if (!descriptor.empty()) {
        config = read_private_json(descriptor, 128 * 1024);
    }

    if (config.at("status") != "incomplete" || config.at("hardware_adapter") != adapter.name ||
        config.at("persistence") != persistence) {
        throw std::runtime_error("RC1 candidate identity or persistence differs");
    }

    const std::string profile = "test-rc1-persistence";
    const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                      (profile + "-" + random_token());
    const auto directory = root / "profiles" / profile, destination = root / ".local/build/output";
    struct Cleanup {
        std::filesystem::path root;

        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    } cleanup{root};
    ensure_private_directory(directory);
    ensure_private_directory(destination.parent_path());
    write_private_json(directory / "profile.json", {{"id", profile}});
    const auto preflight = [&](const Json &input, std::string_view expected) {
        write_private_json(directory / "profile-qnx.json", input);
        requires_error(
                [&] {
                    prepare_qnx_qinggan11_images(root, profile, destination);
                },
                expected);

        if (std::filesystem::exists(destination)) {
            throw std::runtime_error("QNX preflight created output on rejection");
        }
    };
    // The correct descriptor passes adapter and persistence checks before looking for originals.
    preflight(config, "QNX_QINGGAN11_DEVELOPER_ORIGINAL");
    auto bad = config;
    bad.erase("persistence");
    preflight(bad, "QNX_PREPARE_PERSISTENCE_CONTRACT");

    for (const auto &pin :
         qnx_qinggan11_adapter_originals(qnx_adapter("free-11-chinese-20260731-7.3.1").adapter)) {
        bad = config;
        bad["originals"][pin.file]["sha256"] = pin.sha256;
        preflight(bad, "QNX_QINGGAN11_DEVELOPER_ADAPTER");
    }

    Json runtime = {{"guest_arch", "aarch64"},
                    {"persistence", config.at("persistence")},
                    {"images", Json::object()}};
    qnx_runtime_metadata(runtime, qnx_runtime_layout(adapter.name));
    const auto system = persistence.at("system_image").get<std::string>();
    const auto userdata = persistence.at("userdata_image").get<std::string>();

    for (const auto &role : qnx_runtime_layout(profile, runtime).images) {
        const auto bytes = role == system ? 1025ULL << 20 : role == userdata ? 32ULL << 20 : 1;
        runtime["images"][role] = {
                {"file", "qnx/" + role}, {"bytes", bytes}, {"sha256", std::string(64, 'a')}};
    }

    const auto layout = qnx_portable_layout(profile, runtime);
    Json forwarded;
    qnx_runtime_metadata(forwarded, layout);

    if (layout.adapter != adapter.name || layout.images.size() != 11 ||
        !qnx_image_roles(layout).contains(system) || !qnx_image_roles(layout).contains(userdata) ||
        forwarded.at("persistence") != persistence) {
        throw std::runtime_error("RC1 portable layout did not retain both persistent roles");
    }

    auto swapped = persistence, aliased = persistence, extra = persistence, missing = persistence,
         wrong_version = persistence;
    swapped["system_image"] = userdata;
    swapped["userdata_image"] = system;
    aliased["userdata_image"] = system;
    extra["third_image"] = "other.img";
    missing.erase("system_image");
    wrong_version["schema"] = 2;

    for (const auto &invalid : {Json(), missing, swapped, aliased, extra, wrong_version}) {
        bad = config;
        bad["persistence"] = invalid;
        preflight(bad, "QNX_PREPARE_PERSISTENCE_CONTRACT");
        bad = runtime;
        bad["persistence"] = invalid;
        requires_error(
                [&] {
                    qnx_portable_layout(profile, bad);
                },
                "QNX_LAYOUT");
    }

    for (const auto &role : {system, userdata}) {
        bad = runtime;
        bad["images"].erase(role);
        requires_error(
                [&] {
                    qnx_portable_layout(profile, bad);
                },
                "QNX_LAYOUT");
    }

    std::cout << "RC1 persistence preparation and portable layout guards passed\n";
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 2 || argc == 3) {
            const std::string_view mode = argv[1];
            const auto descriptor = argc == 3 ? std::filesystem::canonical(argv[2])
                                              : std::filesystem::path{};

            if (mode == "--rc131-persistence") {
                rc131_persistence(descriptor);

                return 0;
            }

            if (mode == "--rc1-persistence") {
                rc1_persistence(descriptor);

                return 0;
            }
        }

        // The receipt of an OEM source build names the adapter that the acceptance reader
        // selects the layout by. Pinned guest modules are installed as build does; skipped
        // without the imported originals of the profile.
        if (argc == 4 && std::string_view(argv[1]) == "--source-layout") {
            const auto root = std::filesystem::canonical(argv[2]);
            const std::string profile = argv[3];

            if (!std::filesystem::exists(root / ".local/profiles" / profile / "qnx")) {
                std::cout << "imported QNX originals absent; skipped\n";

                return 77;
            }

            const auto output = root / ".local/build" / ("qnx-source-layout-" + random_token());
            Json receipt;

            try {
                receipt = prepare_qnx_images(root, profile, output, false);
            } catch (...) {
                std::filesystem::remove_all(output);
                throw;
            }

            std::filesystem::remove_all(output);
            const auto declared =
                    read_private_json(root / "profiles" / profile / "profile-qnx.json", 128 * 1024)
                            .at("hardware_adapter")
                            .get<std::string>();

            if (qnx_runtime_layout(profile, receipt).adapter != declared) {
                throw std::runtime_error("source receipt adapter differs");
            }

            std::cout << "QNX source receipt layout PASS\n";

            return 0;
        }

        const auto qinggan09_required = qnx_qinggan09_disk_floor + qnx_qinggan09_guest_workspace +
                                        qnx_qinggan09_image_budget;

        if (qnx_qinggan09_source_space_available(qinggan09_required - 1) ||
            !qnx_qinggan09_source_space_available(qinggan09_required) ||
            !qnx_qinggan09_source_space_available(qinggan09_required + 1) ||
            qinggan09_required != (10752ULL << 20)) {
            throw std::runtime_error("Free A9 source graph disk boundary");
        }

        const auto qinggan11_required = qnx_qinggan11_disk_floor + qnx_qinggan11_guest_workspace +
                                        qnx_qinggan11_image_budget;

        if (qnx_qinggan11_source_space_available(qinggan11_required - 1) ||
            !qnx_qinggan11_source_space_available(qinggan11_required) ||
            !qnx_qinggan11_source_space_available(qinggan11_required + 1) ||
            qinggan11_required != (10616ULL << 20)) {
            throw std::runtime_error("Free A11 source graph disk boundary");
        }

        {
            // The incomplete Passion definition publishes its adapter; the standard preparation
            // reaches its guest modules.
            const std::string passion = "test-passion";
            const Json incomplete = {{"schema", 1},
                                     {"status", "incomplete"},
                                     {"hardware_adapter", "passion-11-russian-20260403-2.1.4.80"}};

            if (qnx_profile_adapter(incomplete) != "passion-11-russian-20260403-2.1.4.80" ||
                qnx_profile_adapter(Json{{"hardware_adapter", "free-09-chinese-20260106-6.0.3"}}) !=
                        "free-09-chinese-20260106-6.0.3") {
                throw std::runtime_error("published QNX adapter differs");
            }

            for (const auto &definition :
                 {Json{{"status", "incomplete"}, {"hardware_adapter", nullptr}},
                  Json{{"status", "incomplete"}, {"hardware_adapter", 7}}}) {
                std::string code;
                try {
                    qnx_profile_adapter(definition);
                } catch (const std::runtime_error &error) {
                    code = message_code(error.what());
                }

                if (code != "QNX_PREPARE_ADAPTER") {
                    throw std::runtime_error("unpublished QNX adapter accepted: " +
                                             definition.dump());
                }
            }

            const auto scratch = std::filesystem::temp_directory_path() /
                                 ("qnx-prepare-adapter-" + random_token());
            std::filesystem::create_directories(scratch / "profiles" / passion);
            std::filesystem::create_directories(scratch / ".local/build");
            const auto root = std::filesystem::canonical(scratch);
            write_private_json(root / "profiles" / passion / "profile.json", Json::object());
            write_private_json(root / "profiles" / passion / "profile-qnx.json", incomplete);
            std::string error;
            try {
                prepare_qnx_images(root, passion, root / ".local/build/output", true);
            } catch (const std::exception &failure) {
                error = failure.what();
            }

            std::filesystem::remove_all(root);

            if (!error.starts_with("DOWNLOAD_OFFLINE")) {
                throw std::runtime_error("Passion preparation stopped before its guest modules: " +
                                         error);
            }
        }

        {
            // profile-qnx.json data selects the Kanzi Gauge observer and resolves donor inputs.
            if (!qnx_kanzi_gauge_observer(Json{{"gauge_observer", "kanzi"}}) ||
                qnx_kanzi_gauge_observer(Json::object())) {
                throw std::runtime_error("declared Kanzi Gauge observer differs");
            }

            auto code_of = [](const std::function<void()> &action) {
                try {
                    action();
                } catch (const std::runtime_error &error) {
                    return std::string(message_code(error.what()));
                }

                return std::string();
            };

            if (code_of([] {
                    (void)qnx_kanzi_gauge_observer(Json{{"gauge_observer", "other"}});
                }) != "QNX_PREPARE_GAUGE_OBSERVER") {
                throw std::runtime_error("unknown Gauge observer accepted");
            }

            const auto scratch = std::filesystem::temp_directory_path() /
                                 ("qnx-donor-input-" + random_token());
            std::filesystem::create_directories(scratch / ".local/profiles/test-donor/qnx");
            const auto root = std::filesystem::canonical(scratch);
            const Json input = {{"profile", "test-donor"},
                                {"file", "ifs2_recovery_la.img"},
                                {"sha256", std::string(64, 'a')}};
            const auto donor = qnx_donor_input(root, Json{{"donor_inputs", Json::array({input})}},
                                               "ifs2_recovery_la.img");
            const auto declared =
                    donor.file == root / ".local/profiles/test-donor/qnx/ifs2_recovery_la.img" &&
                    donor.sha256 == std::string(64, 'a');
            auto extra = input, bad_pin = input, bad_profile = input;
            extra["bytes"] = 1;
            bad_pin["sha256"] = "x";
            bad_profile["profile"] = "../test-donor";
            const std::vector<std::pair<Json, std::string>> refused = {
                    {Json::object(), "QNX_DONOR_INPUT_MISSING"},
                    {Json{{"donor_inputs", Json::array({input, input})}}, "QNX_DONOR_INPUT"},
                    {Json{{"donor_inputs", Json::array({extra})}}, "QNX_DONOR_INPUT"},
                    {Json{{"donor_inputs", Json::array({bad_pin})}}, "QNX_DONOR_INPUT"},
                    {Json{{"donor_inputs", Json::array({bad_profile})}}, "QNX_DONOR_INPUT"},
                    {Json{{"donor_inputs", input}}, "QNX_DONOR_INPUT"}};
            std::string refusal;

            for (const auto &[definition, expected] : refused) {
                if (code_of([&] {
                        (void)qnx_donor_input(root, definition, "ifs2_recovery_la.img");
                    }) != expected) {
                    refusal = definition.dump();
                }
            }

            std::filesystem::remove_all(root);

            if (!declared || !refusal.empty()) {
                throw std::runtime_error("donor input resolution differs: " + refusal);
            }
        }

        if (argc == 5 && std::string_view(argv[1]) == "--developer-passion") {
            const auto root = std::filesystem::canonical(argv[2]);
            std::cout << prepare_qnx_passion_developer_images(root, argv[3],
                                                              std::filesystem::absolute(argv[4]))
                                 .dump()
                      << '\n';

            return 0;
        }

        if (argc == 5 && (std::string_view(argv[1]) == "--developer-qinggan11" ||
                          std::string_view(argv[1]) == "--source-qinggan11")) {
            const auto root = std::filesystem::canonical(argv[2]);
            std::cout << prepare_qnx_images(root, argv[3], std::filesystem::absolute(argv[4]), true)
                                 .dump()
                      << '\n';

            return 0;
        }

        if (argc == 5 && std::string(argv[1]) == "--run") {
            const auto root = std::filesystem::canonical(argv[2]);
            std::cout << prepare_qnx_images(root, argv[3], std::filesystem::absolute(argv[4]), true)
                                 .dump()
                      << '\n';

            return 0;
        }

        const std::string launch =
                "QGFX_NATIVE_MCU=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/rpcd dummy &\n";
        const std::string mount =
                "qm_bounded logmount /bin/mount -t qnx6 -o sync=optional /dev/qip/hd1 /log || exit 1\n";
        const std::string monitor =
                "cat > /log/clsboot/unboot.list <<'QIP_MONITOR_ONLY'\n#0_hmimgr\n#23_io-pkt-v6-hc\nQIP_MONITOR_ONLY\n";
        const std::string fixture = "original sysmgr and watchdog\n" + mount + launch + monitor +
                                    "original readiness and services\n";
        const auto actual = qnx_qinggan09_runtime(fixture);
        const auto entropy_begin = actual.find("/usr/sbin/random -t >&2 &\n"),
                   entropy_end = actual.find("echo 'QNET entropy-ready=1'\n", entropy_begin);

        if (entropy_begin == actual.npos || entropy_end == actual.npos ||
            entropy_begin < actual.find(mount) + mount.size() ||
            entropy_end > actual.find("/usr/sbin/qconn")) {
            throw std::runtime_error("Free A9 OEM entropy must be ready before qconn");
        }

        // The guest shell fragments run under the bash of a POSIX host.
        if (!voyemu::os::host_windows) {
            const auto entropy_script = actual.substr(
                    entropy_begin, entropy_end +
                                           std::string("echo 'QNET entropy-ready=1'\n").size() -
                                           entropy_begin);
            const std::string entropy_mock = R"SH(qm_test_steps=0
qm_bounded() { case $1 in random-ready) return $RAND_RC;; *) return 125;; esac; }
function /usr/sbin/random { return 0; }
function kill { builtin [ "$START_RC" -eq 0 ]; }
function [ { if builtin [ "$#" -eq 4 ] && builtin [ "$1" = ! ] && builtin [ "$2" = -c ]; then ! builtin [ "$qm_test_steps" -ge "$READY_AT" ]; else builtin [ "$@"; fi; }
function /bin/sleep { qm_test_steps=$((qm_test_steps+1)); }
)SH";

            for (const auto &values : std::vector<std::vector<int>>{
                         {0, 2, 0, 0}, {9, 2, 0, 1}, {0, 999, 0, 1}, {0, 0, 8, 1}}) {
                ProcessSpec command;
                command.executable = "/bin/bash";
                command.arguments = {"-c", "START_RC=" + std::to_string(values[0]) +
                                                   "\nREADY_AT=" + std::to_string(values[1]) +
                                                   "\nRAND_RC=" + std::to_string(values[2]) + "\n" +
                                                   entropy_mock + entropy_script +
                                                   "echo ENTROPY_ADMITTED\n"};
                const auto result = execute(command, 5000, 4096);

                if (result.timed_out || result.exit_code != values[3] ||
                    (result.output.find("ENTROPY_ADMITTED") != std::string::npos) !=
                            (values[3] == 0)) {
                    throw std::runtime_error("Free A9 entropy daemon/device/RAND readiness gate");
                }
            }
        }

        if (actual.find("QGFX_NATIVE_MCU=1 QGFX_NATIVE_MCU_ASYNC=1 LD_PRELOAD=") == actual.npos ||
            actual.find(monitor) == actual.npos ||
            !actual.ends_with("original readiness and services\n")) {
            throw std::runtime_error("Free A9 MCU/monitor preservation");
        }

        // The Free A11 runtime starts rpcd with the same asynchronous MCU transport.
        const auto async = qnx_native_mcu_async_runtime(fixture);

        if (async.find("QGFX_NATIVE_MCU=1 QGFX_NATIVE_MCU_ASYNC=1 LD_PRELOAD=") == async.npos ||
            async.find(launch) != async.npos || async.size() != fixture.size() + 24) {
            throw std::runtime_error("asynchronous MCU launch of the rpcd runtime");
        }

        for (const auto &invalid : {std::string("missing"), fixture + launch, async}) {
            bool rejected = false;

            try {
                qnx_native_mcu_async_runtime(invalid);
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error("missing/duplicate/already asynchronous rpcd launch");
            }
        }

        const auto
                relay = actual.find(
                        "VOYEMU_QNET_RELAY=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /bin/ls >&2 &\n"),
                qconn = actual.find("/usr/sbin/qconn >&2 &\n");

        if (relay == actual.npos || qconn == actual.npos ||
            relay < actual.find(mount) + mount.size() || qconn < relay ||
            actual.find("/bin/ifconfig tap0 create || exit 1") == actual.npos ||
            actual.find("172.16.100.22 netmask 255.255.255.0 up || exit 1") == actual.npos ||
            actual.find("[ -e /dev/socket ] ||") == actual.npos ||
            actual.find("/bin/io-pkt-v6-hc") != actual.npos) {
            throw std::runtime_error("Free A9 genuine existing-stack TAP/qconn bootstrap");
        }

        for (const auto &invalid :
             {std::string("missing"), fixture + launch, fixture + mount, launch, actual}) {
            bool rejected = false;
            try {
                qnx_qinggan09_runtime(invalid);
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error(
                        "Free A9 missing/duplicate/already-patched anchors accepted");
            }
        }

        // The A9 and A11 direct Gauge launch opts in to the Kanzi observer; point, light and other
        // owners keep their environment.
        const std::string gauge =
                "QGFX_WHEEL_RELAY=0 QGFX_MCU_RELAY=0 QGFX_DLT_TAIL=1 QGFX_THEME_REQUEST_ENTRY=1 "
                "LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/gauge &\n";
        const std::string owners =
                "QGFX_MCD_TRACE=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/point &\n"
                "QGFX_MCD_TRACE=1 LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/light &\n";
        const auto observed_gauge = qnx_kanzi_gauge_runtime(owners + gauge);

        if (observed_gauge !=
                    owners + "QGFX_WHEEL_RELAY=0 QGFX_MCU_RELAY=0 QGFX_DLT_TAIL=1 "
                             "QGFX_THEME_REQUEST_ENTRY=1 QGFX_CLUSTER_UI=1 "
                             "LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb /usr/bin/gauge &\n" ||
            qnx_qinggan09_runtime(fixture + gauge, {}, true) !=
                    qnx_kanzi_gauge_runtime(qnx_qinggan09_runtime(fixture + gauge))) {
            throw std::runtime_error("Kanzi observer opt-in must be scoped to the Gauge launch");
        }

        for (const auto &invalid : {owners, owners + gauge + gauge, observed_gauge}) {
            bool rejected = false;
            try {
                (void)qnx_kanzi_gauge_runtime(invalid);
            } catch (const std::runtime_error &error) {
                rejected = std::string_view(error.what()) ==
                           "QNX_KANZI_GAUGE: QNX preparation check failed";
            }

            if (!rejected) {
                throw std::runtime_error("Kanzi Gauge missing, duplicate or repeated opt-in");
            }
        }

        const std::string persistent_fixture =
                "automount=hd0:/:qnx6:ro,after &\n" + mount + monitor +
                "qm_bounded vardirs old-volatile-alias\n/bin/pps -m /var/pps -p /var/pps_persist\n" +
                launch +
                "/usr/bin/setting &\nqm_setting=$!\n"
                "qm_observer_hash=$(/bin/openssl dgst -sha256 /proc/boot/bin/qditest)\n"
                "echo 'QIP OBSERVER IFS-loader-probe-passed'\n"
                "LD_PRELOAD=/proc/boot/bin/qditest /usr/bin/hmimgr &\n"
                "qm_hmi=$!\n/bin/sleep 3\n/bin/cat /log/hmi-console.log\n"
                "if ! kill -0 \"$qm_hmi\" 2>/dev/null || /bin/grep -q 'FATAL:' /log/hmi-console.log; then echo 'QIP FAIL hmi-startup'; exit 1; fi\n"
                "echo \"QIP HMI startup-alive=$qm_hmi\"\n"
                "qm_background=$!\nQGFX_MCD_TRACE=1 /usr/bin/point &\n"
                "QGFX_MCD_TRACE=1 /usr/bin/light &\nQGFX_MCD_TRACE=1 /usr/bin/gauge &\n# Stream the real Screen composition\nqm_export_screen &\nqm_export=$!\n"
                "kill \"$qm_gauge\" 2>/dev/null\nwait \"$qm_gauge\"\necho \"QMC GAUGE exit=$?\"\n"
                "for qm_service in \"$qm_background\" \"$qm_point\" \"$qm_light\" \"$qm_ivcd\"; do wait \"$qm_service\"; done\n";
        const auto persistent = qnx_qinggan09_runtime(
                persistent_fixture,
                "echo persistent-stage\nqm_render_preload=extensions:render\nqm_observer_preload=extensions:observer\n");

        if (persistent.find("ro,after qnx6 sync=optional &") == persistent.npos ||
            persistent.find("old-volatile-alias") != persistent.npos ||
            persistent.find("echo persistent-stage") > persistent.find("/bin/pps -m") ||
            persistent.find("LD_PRELOAD=\"$qm_render_preload\" /usr/bin/rpcd") == persistent.npos ||
            persistent.find("LD_PRELOAD=\"$qm_observer_preload\"") == persistent.npos) {
            throw std::runtime_error(
                    "persistent root options, stage order, and preload composition");
        }

        // The qinggan09 root carries the mount utility that the relay remounts /var with.
        if (persistent.find("VOYEMU_QNET_MOUNT=/bin/mount VOYEMU_QNET_RELAY=1 "
                            "LD_PRELOAD=/proc/boot/bin/Snapdragon.rgb") == persistent.npos ||
            persistent.find("${LD_PRELOAD:+") != persistent.npos) {
            throw std::runtime_error(
                    "infrastructure preload changed or observer reads ambient preload");
        }

        // The guest shell regression runs under the bash of a POSIX host.
        if (!voyemu::os::host_windows) {
            const auto source_root = std::filesystem::path(__FILE__)
                                             .parent_path()
                                             .parent_path()
                                             .parent_path()
                                             .parent_path();
            // The scripts start and stop fixture processes; parallel tests slow them down.
            constexpr int shell_timeout_ms = 30000;
            ProcessSpec preload_test;
            preload_test.executable = "/bin/bash";
            preload_test.arguments = {
                    (source_root / "src/guest/qnx/persistent-runtime.test.sh").string()};
            const auto preload_result = execute(preload_test, shell_timeout_ms, 8192);

            if (preload_result.timed_out || preload_result.exit_code != 0) {
                throw std::runtime_error(
                        "persistent preload shell regression: " +
                        std::string(preload_result.timed_out ? "timed out: " : "") +
                        preload_result.output);
            }

            auto source_text = [](const std::filesystem::path &file) {
                std::ifstream stream(file);

                if (!stream) {
                    throw std::runtime_error("runtime source unavailable");
                }

                return std::string(std::istreambuf_iterator<char>(stream), {});
            };
            const auto owner_stage =
                    source_text(source_root / "src/guest/qnx/persistent-runtime.sh");
            const auto assembled = qnx_qinggan09_runtime(
                    source_text(source_root / "src/guest/qnx/qnx-runtime.sh"), owner_stage);

            if (assembled.find("qm_sc ensure\n") > assembled.find("/usr/bin/sysmgr &")) {
                throw std::runtime_error("A9 supervised owner config order");
            }

            const auto observed = qnx_qinggan09_runtime(
                    source_text(source_root / "src/guest/qnx/qnx-runtime.sh"), owner_stage, true);
            // The supervisor stage of each prepared script runs against a stand-in guest module,
            // which requires the Kanzi Gauge switch exactly when the profile observes Gauge.
            ensure_private_directory(source_root / ".local/build");
            const auto scripts = std::filesystem::canonical(source_root / ".local/build") /
                                 ("qnx-prepare-supervisor-" + random_token());
            struct Cleanup {
                std::filesystem::path root;

                ~Cleanup() {
                    std::error_code ec;
                    std::filesystem::remove_all(root, ec);
                }
            } scripts_cleanup{scripts};
            ensure_private_directory(scripts);

            for (const auto &[name, script, observer] :
                 std::array<std::tuple<const char *, const std::string *, bool>, 4>{
                         {{"assembled.sh", &assembled, false},
                          {"observed.sh", &observed, true},
                          {"assembled-as-observed.sh", &assembled, true},
                          {"observed-as-assembled.sh", &observed, false}}}) {
                {
                    std::ofstream stream(scripts / name, std::ios::binary);
                    stream << *script;
                }
                preload_test.arguments = {
                        (source_root / "src/guest/qnx/persistent-supervisor.test.sh").string(),
                        (scripts / name).string()};

                if (observer) {
                    preload_test.arguments.emplace_back("cluster-ui");
                }

                const auto result = execute(preload_test, 5000, 8192);
                const bool matching = (script == &observed) == observer;

                if (result.timed_out || (result.exit_code == 0) != matching) {
                    throw std::runtime_error(
                            std::string("A9 Kanzi observer must be scoped to Gauge: ") + name +
                            " " + result.output);
                }
            }

            // Every fetched original of a qinggan09 adapter profile has the ssplash slack.
            for (const auto &entry :
                 std::filesystem::directory_iterator(source_root / "profiles")) {
                const auto definition = entry.path() / "profile-qnx.json";
                const auto original_ifs = source_root / ".local/profiles" /
                                          entry.path().filename() / "qnx/ifs2_la.img";

                if (!std::filesystem::is_regular_file(definition) ||
                    read_private_json(definition, 128 * 1024).value("hardware_adapter", "") !=
                            "free-09-chinese-20260106-6.0.3" ||
                    !std::filesystem::is_regular_file(original_ifs)) {
                    continue;
                }

                const auto display = read_qnx_imagefs_file(source_text(original_ifs),
                                                           "ifs_display.img");
                const auto before = read_qnx_imagefs_file(display, "bin/ssplash");
                (void)replace_qnx_imagefs_file_in_zero_padding(
                        display, "bin/ssplash", sha256_bytes(before),
                        prepare_qnx_guest_shell(observed), 4096);
            }

            preload_test.arguments = {
                    (source_root / "src/guest/qnx/persistent-supervisor.test.sh").string()};
            const auto supervisor_result = execute(preload_test, shell_timeout_ms, 8192);

            if (supervisor_result.timed_out || supervisor_result.exit_code != 0) {
                throw std::runtime_error(
                        "persistent supervisor lifecycle regression: " +
                        std::string(supervisor_result.timed_out ? "timed out: " : "") +
                        supervisor_result.output);
            }

            std::cout << "A9 persistent=" << owner_stage.size() << " assembled=" << assembled.size()
                      << " bytes\n";
            preload_test.arguments = {
                    (source_root / "src/guest/qnx/persistent-owner-restart.test.sh").string(),
                    (source_root / "src/guest/qnx/persistent-runtime.sh").string(),
                    (source_root / "src/guest/qnx/qnx-runtime.sh").string(), observed};
            const auto owner_result = execute(preload_test, shell_timeout_ms, 8192);

            if (owner_result.timed_out || owner_result.exit_code != 0) {
                throw std::runtime_error("persistent supervised owner regression: " +
                                         std::string(owner_result.timed_out ? "timed out: " : "") +
                                         owner_result.output);
            }
        }

        for (const auto &invalid :
             {fixture, persistent_fixture + "automount=hd0:/:qnx6:ro,after &\n"}) {
            bool rejected = false;
            try {
                qnx_qinggan09_runtime(invalid, "echo persistent-stage\n");
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error(
                        "persistent runtime accepted missing or duplicate root driver");
            }
        }

        {
            const auto test_source_root = std::filesystem::path(__FILE__)
                                                  .parent_path()
                                                  .parent_path()
                                                  .parent_path()
                                                  .parent_path();
            ensure_private_directory(test_source_root / ".local/build");
            const auto fixture_root =
                    std::filesystem::canonical(test_source_root / ".local/build") /
                    ("qnx-qinggan11-alias-test-" + random_token());
            struct Cleanup {
                std::filesystem::path root;

                ~Cleanup() {
                    std::error_code ec;
                    std::filesystem::remove_all(root, ec);
                }
            } cleanup{fixture_root};
            const std::string base = "test-qinggan11", alias = "qinggan11-test-copy",
                              other = "test-qinggan09";
            ensure_private_directory(fixture_root / "profiles" / base);
            ensure_private_directory(fixture_root / "profiles" / alias);
            ensure_private_directory(fixture_root / "profiles" / other);
            ensure_private_directory(fixture_root / ".local/build");
            Json originals = Json::object();

            for (const auto &pin : qnx_qinggan11_adapter_originals(
                         qnx_adapter("free-11-chinese-20260731-7.3.1").adapter)) {
                originals[pin.file] = {
                        {"file", pin.file}, {"bytes", pin.bytes}, {"sha256", pin.sha256}};
            }

            const Json config = {{"schema", 1},
                                 {"hardware_adapter", "free-11-chinese-20260731-7.3.1"},
                                 {"gauge_observer", "kanzi"},
                                 {"persistence",
                                  {{"schema", 1},
                                   {"system_image", "sysla-gpt-ramdisk-v3.img"},
                                   {"userdata_image", "userdata-qnx6.img"}}},
                                 {"originals", originals}};
            write_private_json(fixture_root / "profiles" / base / "profile.json", {{"id", base}});
            write_private_json(fixture_root / "profiles" / other / "profile.json", {{"id", other}});
            write_private_json(
                    fixture_root / "profiles" / other / "profile-qnx.json",
                    {{"schema", 1}, {"hardware_adapter", "free-09-chinese-20260106-6.0.3"}});
            write_private_json(fixture_root / "profiles" / base / "profile-qnx.json", config);
            write_private_json(fixture_root / "profiles" / alias / "profile-qnx.json", config);
            const Json alias_definition = {
                    {"id", alias}, {"capture", {{"profile", alias}, {"referenceProfile", base}}}};
            const auto destination = fixture_root / ".local/build/output";
            auto refused = [&](const Json &definition, const std::string &expected) {
                write_private_json(fixture_root / "profiles" / alias / "profile.json", definition);
                bool matched = false;
                try {
                    (void)prepare_qnx_qinggan11_images(fixture_root, alias, destination);
                } catch (const std::exception &e) {
                    matched = std::string(e.what()).starts_with(expected);

                    if (!matched) {
                        throw std::runtime_error("qinggan11 alias expected " + expected + ", got " +
                                                 e.what());
                    }
                }

                if (!matched || std::filesystem::exists(destination)) {
                    throw std::runtime_error(
                            "qinggan11 alias mutated output or admitted absent inputs");
                }
            };
            refused(alias_definition, "QNX_ORIGINALS_REFERENCE_MISSING");
            auto bad = alias_definition;
            bad["capture"]["referenceProfile"] = other;
            refused(bad, "QNX_QINGGAN11_DEVELOPER_IDENTITY");
            bad["capture"]["referenceProfile"] = "test-absent";
            refused(bad, "QNX_QINGGAN11_DEVELOPER_IDENTITY");
            bad = alias_definition;
            bad["capture"]["profile"] = "foreign";
            refused(bad, "QNX_QINGGAN11_DEVELOPER_IDENTITY");
            auto changed = config;
            changed["unexpected_alias_drift"] = true;
            write_private_json(fixture_root / "profiles" / alias / "profile-qnx.json", changed);
            refused(alias_definition, "QNX_QINGGAN11_DEVELOPER_IDENTITY");
            // The Free A11 cluster requires the persistent system and userdata contract.
            auto volatile_config = config;
            volatile_config.erase("persistence");
            write_private_json(fixture_root / "profiles" / base / "profile-qnx.json",
                               volatile_config);
            write_private_json(fixture_root / "profiles" / alias / "profile-qnx.json",
                               volatile_config);
            refused(alias_definition, "QNX_PREPARE_PERSISTENCE_CONTRACT");
        }
        bool dev_failed = false;
        try {
            prepare_qnx_qinggan11_developer_images("relative", "invalid", {});
        } catch (...) {
            dev_failed = true;
        }

        if (!dev_failed) {
            throw std::runtime_error("developer relative root accepted");
        }

        bool passion_failed = false;
        try {
            prepare_qnx_passion_developer_images("relative", "invalid", {});
        } catch (...) {
            passion_failed = true;
        }

        if (!passion_failed) {
            throw std::runtime_error("Passion developer relative root accepted");
        }

        bool failed = false;
        try {
            prepare_qnx_images("relative", "invalid", {});
        } catch (...) {
            failed = true;
        }

        if (!failed) {
            throw std::runtime_error("relative project accepted");
        }

        std::cout << "raw QNX preparation preflight guards passed\n";

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}

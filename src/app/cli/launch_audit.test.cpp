#include "launch_audit.hpp"
#include "android_launch_adb.hpp"
#include "os/path_encoding.hpp"
#include "session_internal.hpp"
#include <cassert>
#include <exception>
#include <fstream>
#include <iostream>
using namespace voyemu;

int main(int argc, char **argv) try {
    assert(argc == 2);
    const auto root = std::filesystem::canonical(argv[1]) / ".local/build/tmp" /
                      path_from_utf8("launch-audit Путь 中文 🚗 " + random_token());
    ensure_private_directory(root);
    const auto sdk = root / "sdk", asset = root / "icon.svg", program = root / "voyemu";
    std::ofstream(sdk) << "SDK";
    std::ofstream(asset) << "SVG";
    std::ofstream(program) << "new build";
    const auto sdk_pin = Json{{"path", path_utf8(sdk)}, {"sha256", sha256_file(sdk)}},
               asset_pin = Json{{"path", path_utf8(asset)}, {"sha256", sha256_file(asset)}},
               old_program = Json{{"path", path_utf8(program)}, {"sha256", std::string(64, 'a')}};
    Json launch{{"schema", 1},
                {"executable", path_utf8(sdk)},
                {"pins", Json::array({sdk_pin, asset_pin, old_program})},
                {"frontend",
                 {{"schema", 1},
                  {"backend", "voyemu"},
                  {"executable", path_utf8(program)},
                  {"pins", Json::array({asset_pin, old_program})}}}};
    audit_launch_pins(launch);
    const auto session = root / "session";
    const Json qemu{{"executable", path_utf8(sdk)},
                    {"args", {"-kernel", path_utf8(asset), "${SESSION}/qnx-ram.bin"}},
                    {"env", {{"TMP", "${SESSION}"}}}};
    const auto receipt =
            Json::parse(Json{{"schema", 1}, {"qemu", qemu}, {"pins", {sdk_pin, asset_pin}}}.dump());
    session_detail::validate_pins(receipt);
    session_detail::validate_pins(receipt, true);
    const auto process = session_detail::launch_spec(receipt.at("qemu"), session, "token");
    assert(process.executable == sdk && process.directory == session);
    assert(process.arguments.size() == 3 &&
           receipt.at("pins").at(1).at("path") == process.arguments.at(1));
    assert(path_from_utf8(process.arguments.at(2)) == session / "qnx-ram.bin");
    assert(process.environment.at("TMP") == path_utf8(session));
    auto reject = [&](const Json &value) {
        bool failed = false;
        try {
            audit_launch_pins(value);
        } catch (const std::exception &error) {
            failed = std::string(error.what()).starts_with("LAUNCH_PIN:");
        }

        assert(failed);
    };
    auto ready = launch;
    normalize_ready_android_adb(ready);
    audit_launch_pins(ready);
    assert(ready.at("adb_transport") == "direct" && ready.at("pins") == launch.at("pins"));
    auto sdk_adb = launch;
    sdk_adb["adb"] = path_utf8(root / "platform-tools" / "adb");
    bool sdk_adb_rejected = false;
    try {
        normalize_ready_android_adb(sdk_adb);
    } catch (const std::exception &error) {
        sdk_adb_rejected = std::string(error.what()).starts_with("LAUNCH_SCHEMA:");
    }

    assert(sdk_adb_rejected);
    std::ofstream(asset) << "changed";
    reject(ready);
    reject(launch);
    std::ofstream(asset) << "SVG";
    audit_launch_pins(launch);
    auto custom = launch;
    custom["frontend"]["executable"] = path_utf8(root / "fixture-backend");
    custom["frontend"]["backend"] = "custom";
    reject(custom);
    std::ofstream(sdk) << "changed";
    reject(launch);
    std::filesystem::remove_all(root);
    std::cout << "Explicit check audits SDK/assets and leaves current Voyemu version unbound\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

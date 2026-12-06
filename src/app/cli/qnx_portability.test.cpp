#include "archive_fixture.hpp"
#include "host_payload.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "process.hpp"
#include "profile_catalog.hpp"
#include "profile_runtime.hpp"
#include "qnx_host.hpp"
#include "qnx_host_prebuilt.hpp"
#include "qnx_runtime_layout.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <csignal>
#include <iostream>
#include <map>
#include <thread>

using namespace voyemu;

namespace {
const std::string &fixture_profile() {
    static const auto id =
            embedded_profile_names(ProfilePlatform::qinggan09, ProfileBoard::sa8155).at(0);

    return id;
}

volatile std::sig_atomic_t engine_stopped = 0;

void stop_engine(int) {
    engine_stopped = 1;
}

int stub_engine(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "-serial" &&
            std::string_view(argv[i + 1]).starts_with("file:")) {
            std::ofstream(argv[i + 1] + 5) << "synthetic engine started\n";
        }
    }

    std::signal(SIGTERM, stop_engine);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);

    while (!engine_stopped && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }

    return 0;
}

Json cache_archive(const std::filesystem::path &download, const std::string &name,
                   const std::vector<ArchiveFixtureEntry> &entries) {
    ensure_private_directory(download);
    const auto archive = download / (name + ".zip");
    write_archive_fixture(archive, entries, true);
    const auto pin = sha256_file(archive);
    std::filesystem::rename(archive, download / (pin + ".blob"));

    return {{"url", "https://fixture.invalid/" + name + ".zip"}, {"sha256", pin}};
}

void cache_host_tools(const std::filesystem::path &root, const std::filesystem::path &scratch) {
    auto tools = embedded_toolchain_manifest();
    const auto cache = root / ".local/toolchains/downloads";
    const auto host = std::string(os::dependency_system);
    auto &pins = tools["sdk"]["archives"][host];
    auto &emulator_pin = pins.contains("emulatorByArch") ? pins["emulatorByArch"]["arm64"]
                                                         : pins["emulator"];
    const std::string binary = os::executable_format == "Mach-O"
                                       ? std::string("\xcf\xfa\xed\xfe", 4)
                                       : std::string("\177ELF", 4);
    const auto properties = [](const Json &value) {
        return "Pkg.Revision=" + value.get<std::string>() + "\n";
    };

    pins["platformTools"] = cache_archive(
            cache / "native", "platform-tools",
            {{"platform-tools/source.properties", properties(tools["sdk"]["platformTools"])},
             {"platform-tools/adb", binary}});
    emulator_pin = cache_archive(
            cache / "native", "emulator",
            {{"emulator/source.properties", properties(tools["sdk"]["emulator"])},
             {"emulator/emulator", binary},
             {"emulator/lib64/gles_angle/libEGL" + std::string(os::shared_library_suffix), "EGL"},
             {"emulator/lib64/gles_angle/libGLESv2" + std::string(os::shared_library_suffix),
              "GLES"}});
    pins["buildTools"] = cache_archive(
            cache / "native", "build-tools",
            {{"build-tools/source.properties", properties(tools["sdk"]["buildTools"])},
             {"build-tools/aapt2", binary},
             {"build-tools/zipalign", binary}});

    const bool macos = os::platform_name == "macOS";
    const std::string section = macos ? "macos_arm64" : "linux_x64";
    const Json recipe{{"version", "11.1.2"}};
    const auto payload = scratch / "engine";
    ensure_private_directory(payload);
    const auto engine = payload / "qemu-system-aarch64";
    std::filesystem::copy_file(os::executable_path(), engine);
    write_private_json(payload / "qnx-host.json",
                       {{"schema", 1},
                        {"recipe", recipe},
                        {"component_sha256", sha256_bytes(recipe.dump())},
                        {"executable_sha256", sha256_file(engine)}});
    const auto download = pinned_asset_cache(root), asset = download / "engine.zip";
    ensure_private_directory(download);
    write_qnx_host_asset(payload, asset, true, macos ? "macos-arm64" : "linux-x64");
    const auto sha = sha256_file(asset);
    std::filesystem::rename(asset, download / (sha + ".blob"));
    tools["qnxEngines"] = {
            {section, {{"url", "https://fixture.invalid/engine.zip"}, {"sha256", sha}}}};
    write_private_json(root / "toolchain-catalog.json", tools, 1 << 20);
    write_private_json(root / "qnx-catalog.json", {{section, recipe}});
}

void prepare_stopped_machine(const std::filesystem::path &source) {
    const auto &profile = fixture_profile();
    auto definition = embedded_profile(profile).at("definition");

    definition.at("android").erase("development_kernel");
    const auto image = [&](const std::string &relative) {
        const auto path = source / relative;
        std::ofstream(path, std::ios::binary) << relative;

        if (relative == "android/cache.img") {
            std::filesystem::resize_file(path, 69206016);
            std::fstream cache(path, std::ios::in | std::ios::out | std::ios::binary);
            cache.seekp(1080);
            cache.put(0x53);
            cache.put(static_cast<char>(0xef));
        }

        return Json{{"file", relative},
                    {"bytes", std::filesystem::file_size(path)},
                    {"sha256", sha256_file(path)}};
    };

    ensure_private_directory(source / "android");
    ensure_private_directory(source / "qnx");
    Json android = {{"api", 28},
                    {"abi", "arm64-v8a"},
                    {"base_archive_sha256", definition.at("android").at("sha256")},
                    {"images", Json::object()}};

    for (const auto *name :
         {"system.img", "vendor.img", "encryptionkey.img", "userdata-qemu.img", "cache.img"}) {
        android["images"][name] = image(std::string("android/") + name);
    }

    Json cluster{{"guest_arch", "aarch64"},
                 {"hardware_adapter", "free-09-chinese-20260106-6.0.3"},
                 {"images", Json::object()}};

    for (const auto &name : qnx_runtime_layout("free-09-chinese-20260106-6.0.3").images) {
        cluster["images"][name] = image("qnx/" + name);
    }

    write_private_json(source / "profile.json", definition);
    write_private_json(source / "runtime.json",
                       {{"schema", 1},
                        {"kind", "portable-guest-runtime"},
                        {"profile", profile},
                        {"profile_sha256", sha256_file(source / "profile.json")},
                        {"android", android},
                        {"qnx", cluster}});
}

void exercise(const std::filesystem::path &launcher) {
    const auto scratch = std::filesystem::canonical(std::filesystem::current_path()) /
                         ".local/build/tmp" / ("qnx-portability-" + random_token());
    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{scratch};

    const auto root = scratch / "destination";

    ensure_private_directory(root);
    std::filesystem::copy_file(launcher, host_program(root));
    const auto source = scratch / "origin/machine", machine = root / "machines/copied-machine";
    prepare_stopped_machine(source);
    ensure_private_directory(machine.parent_path());
    std::filesystem::copy(source, machine, std::filesystem::copy_options::recursive);
    std::filesystem::remove_all(source);
    cache_host_tools(root, scratch);

    const auto run = [&](std::vector<std::string> args) {
        args.push_back("--lang=en");
        ProcessSpec spec{.executable = host_program(root),
                         .arguments = std::move(args),
                         .directory = root,
                         .output = scratch / "command.log"};

        return execute(spec, 20000);
    };
    const auto bindings = qnx_host_bindings_path(root);
    const auto snapshot = [&] {
        std::map<std::filesystem::path, Json> files;

        for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
            files.emplace(entry.path(),
                          entry.is_regular_file() ? cache_file_identity(entry.path()) : Json());
        }

        return files;
    };
    const auto pristine = snapshot();
    const auto checked = run({"check", machine.string()});
    const Check require{"FIXTURE"};
    require(checked.exit_code == 0, checked.output);
    require(snapshot() == pristine, "check changed the destination tree");

    // A machine prepared on locally built assets is not portable.
    const auto manifest = machine / "runtime.json";
    const auto published = read_private_json(manifest);
    auto local = published;
    local["unpublished_assets"] = {std::string(64, '1')};
    write_private_json(manifest, local);
    const auto unpublished = run({"check", machine.string()});
    require(unpublished.exit_code != 0 &&
                    unpublished.output.find("ASSET_UNPUBLISHED:") != std::string::npos,
            unpublished.output);
    write_private_json(manifest, published);

    const auto deps = run({"deps", "--offline"});
    require(deps.exit_code == 0, deps.output);
    require(std::filesystem::is_regular_file(bindings),
            "deps did not publish the QNX host binding");
    const auto binding = qnx_host_binding_view(root, read_private_json(bindings));
    const auto binding_identity = cache_file_identity(bindings);
    const auto repeated = run({"deps", "--offline"});
    require(repeated.exit_code == 0, repeated.output);
    require(cache_file_identity(bindings) == binding_identity, "deps rewrote the existing binding");

    const auto started = run({"start", machine.string(), "--multimedia=off", "--cluster=on",
                              "--background", "--seconds", "8"});
    require(started.exit_code == 0, started.output);
    const auto &profile = fixture_profile();
    const auto machine_id = machine_identity(profile, machine.filename().string());
    const auto active = native_current_active_directory(root, profile, machine_id) /
                        (profile + ".json");
    const auto session = read_private_json(active).at("directory").get<std::string>();
    const auto serial = std::filesystem::path(session) / "qnx-serial.log";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

    while (!std::filesystem::is_regular_file(serial) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }

    const auto engine_started = std::filesystem::is_regular_file(serial);
    const auto stopped = run({"stop", machine.string()});
    require(stopped.exit_code == 0, stopped.output);
    require(engine_started, "the configured stub engine was not launched");
    const auto launch = profile_launch_directory(root, profile, machine_id) / "cluster-launch.json";
    const auto cluster = read_private_json(launch);
    require(cluster.at("qemu").at("executable") == binding.at("qnx_qemu") &&
                    cluster.at("graphics").at("angle") == binding.at("angle") &&
                    cluster.at("graphics").at("executable") == host_program(root).string(),
            "copied machine did not use the destination tools");
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (os::executable_path().filename() == "qemu-system-aarch64") {
            return stub_engine(argc, argv);
        }

        if (argc != 2) {
            throw VoyemuError("FIXTURE", "test launcher path required");
        }

        exercise(std::filesystem::canonical(argv[1]));

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

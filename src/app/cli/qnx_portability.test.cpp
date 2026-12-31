#include "archive_fixture.hpp"
#include "host_payload.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "portable_runtime.hpp"
#include "process.hpp"
#include "profile_catalog.hpp"
#include "profile_runtime.hpp"
#include "project_files.hpp"
#include "qnx_host.hpp"
#include "qnx_host_prebuilt.hpp"
#include "qnx_runtime_layout.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <csignal>
#include <iostream>
#include <map>
#include <thread>

namespace voyemu {
void use_portability_catalogs(const std::filesystem::path &root);
}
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
    std::filesystem::rename(archive, download / ("archive-" + pin + ".blob"));

    return {{"url", "https://fixture.invalid/" + name + ".zip"}, {"sha256", pin}};
}

void cache_host_tools(const std::filesystem::path &root, const std::filesystem::path &scratch,
                      bool executable = true) {
    auto tools = embedded_project_file_json("src/app/toolchain.json", 1 << 20);
    const auto cache = pinned_asset_cache(root);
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
            cache, "platform-tools",
            {{"platform-tools/source.properties", properties(tools["sdk"]["platformTools"])},
             {"platform-tools/adb", binary}});
    emulator_pin = cache_archive(
            cache, "emulator",
            {{"emulator/source.properties", properties(tools["sdk"]["emulator"])},
             {"emulator/emulator", binary},
             {"emulator/qemu-img", binary},
             {"emulator/lib64/gles_angle/libEGL" + std::string(os::shared_library_suffix),
              R"("EGL")"},
             {"emulator/lib64/gles_angle/libGLESv2" + std::string(os::shared_library_suffix),
              R"("GLES")"}});
    pins["buildTools"] = cache_archive(
            cache, "build-tools",
            {{"build-tools/source.properties", properties(tools["sdk"]["buildTools"])},
             {"build-tools/aapt2", binary},
             {"build-tools/zipalign", binary}});

    const bool macos = os::platform_name == "macOS";
    auto &angle_pins = tools["sdk"]["runtimeFilePins"][host][macos ? "arm64" : "x64"]["files"];
    const auto suffix = std::string(os::shared_library_suffix);
    angle_pins["emulator/lib64/gles_angle/libEGL" + suffix] = sha256_bytes(R"("EGL")");
    angle_pins["emulator/lib64/gles_angle/libGLESv2" + suffix] = sha256_bytes(R"("GLES")");
    const std::string section = macos ? "macos_arm64" : "linux_x64";
    const Json recipe{{"version", "11.1.2"}};
    const auto payload = scratch / "engine";
    ensure_private_directory(payload);
    const auto engine = payload / "qemu-system-aarch64";

    if (executable) {
        std::filesystem::copy_file(os::executable_path(), engine);
    } else {
        write_private_json(engine, {{"fixture", "engine"}});
    }

    write_private_json(payload / "qnx-host.json",
                       {{"schema", 1},
                        {"recipe", recipe},
                        {"component_sha256", sha256_bytes(recipe.dump())},
                        {"executable_sha256", sha256_file(engine)}});
    const auto download = pinned_asset_cache(root), asset = download / "engine.zip";
    ensure_private_directory(download);
    write_qnx_host_asset(payload, asset, true, macos ? "macos-arm64" : "linux-x64");
    const auto sha = sha256_file(asset);
    std::filesystem::rename(asset, tool_file(root, sha));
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

QnxHostFiles fixture_plan(const std::filesystem::path &root) {
    const bool mac = os::platform_name == "macOS";
    const std::string section = mac ? "macos_arm64" : "linux_x64";
    const auto &recipe = qnx_host_catalog().at(section);
    const auto archive = qnx_host_prebuilt_pin(section).at("sha256").get<std::string>();

    return qnx_host_files(root, recipe, mac ? "macos" : "linux", archive);
}

void relocated_bindings(const std::filesystem::path &scratch) {
    const Check require{"FIXTURE"};
    const auto original = scratch / "original", copy = scratch / "copy", moved = scratch / "moved";
    const auto seed = scratch / "external-machine";

    ensure_private_directory(original);
    cache_host_tools(original, scratch, false);
    use_portability_catalogs(original);
    prepare_stopped_machine(seed);
    const auto &profile = fixture_profile();
    const auto machine = machine_identity(profile, seed.filename().string());
    const auto plan = fixture_plan(original);
    const auto engine = (plan.engine / plan.binary).lexically_relative(original);
    const auto directory = plan.record.lexically_relative(original);
    const std::filesystem::path angle = ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
    ensure_private_directory(original / angle);
    write_private_json(host_program(original), {{"fixture", "launcher"}});

    for (const auto *name : {"libEGL", "libGLESv2"}) {
        write_private_json_bytes(original / angle / (name + std::string(os::shared_library_suffix)),
                                 std::string_view(name) == "libEGL" ? R"("EGL")" : R"("GLES")");
    }

    const auto previous = ensure_qnx_host_bindings(original, true);
    verify_qnx_installation(original, plan);
    const auto bind = [&](const auto &root) {
        return bind_machine_configuration(root, profile, machine, seed, host_program(root), false,
                                          true) /
               "cluster-launch.json";
    };
    const auto cached = bind(original);
    const auto original_launch = cache_file_identity(cached);
    const auto original_binding = cache_file_identity(qnx_host_bindings_path(original));
    std::filesystem::copy(original, copy, std::filesystem::copy_options::recursive);
    // A restrictive umask can strip the group bits of the installed engine during copy.
    std::filesystem::permissions(copy / engine,
                                 std::filesystem::status(original / engine).permissions());
    const auto destination = bind(copy);
    const auto current = read_private_json(destination);
    require(current.at("qemu").at("executable") == (copy / engine).string() &&
                    current.at("graphics").at("angle") == (copy / angle).string() &&
                    current.at("graphics").at("executable") == host_program(copy).string(),
            "cached cluster mixed the original and copied installations");
    require(cache_file_identity(cached) == original_launch &&
                    cache_file_identity(qnx_host_bindings_path(original)) == original_binding,
            "copy wrote to the original installation");
    const auto binding = qnx_host_bindings_path(copy);
    require(read_private_json(binding) == previous, "launch rewrote shared bindings");
    const auto bad = [&] {
        const auto unchanged = cache_file_identity(binding);

        for (bool prepare : {false, true}) {
            bool rejected = false;
            try {
                if (prepare) {
                    (void)ensure_qnx_host_bindings(copy, true);
                } else {
                    (void)bind(copy);
                }
            } catch (const std::exception &) {
                rejected = true;
            }

            require(rejected && cache_file_identity(binding) == unchanged &&
                            read_private_json(destination) == current,
                    "changed tool accepted or configuration rewritten");
        }
    };

    for (const auto &file : {engine, directory / "qnx-host.json", directory / "files.json",
                             std::filesystem::path("voyemu"),
                             angle / ("libEGL" + std::string(os::shared_library_suffix)),
                             angle / ("libGLESv2" + std::string(os::shared_library_suffix))}) {
        const auto mode = std::filesystem::status(copy / file).permissions();
        const auto bytes = read_private_json_bytes(copy / file);
        write_private_json(copy / file, {{"substitution", true}});
        bad();
        write_private_json_bytes(copy / file, bytes);
        std::filesystem::permissions(copy / file, mode);
        require(qnx_host_binding_view(copy, previous).at("qnx_qemu") == (copy / engine).string(),
                "tool fixture did not recover");
    }

    const auto zip = copy / plan.archive.lexically_relative(original);
    std::filesystem::rename(zip, copy / "saved-zip");
    bad();
    write_private_json(zip, {{"substitution", true}});
    bad();
    std::filesystem::remove(zip);
    std::filesystem::rename(copy / "saved-zip", zip);
    std::filesystem::rename(copy / angle, copy / "saved-angle");
    std::filesystem::create_directory_symlink(original / angle, copy / angle);
    bad();
    std::filesystem::remove(copy / angle);
    std::filesystem::rename(copy / "saved-angle", copy / angle);
    auto mixed = previous;
    mixed["graphics"] = host_program(copy).string();
    mixed["pins"][1]["path"] = mixed.at("graphics");
    write_private_json(binding, mixed);
    bad();
    write_private_json(binding, previous);
    std::filesystem::rename(original, moved);
    // No old tree or cached launch is available for this second machine.
    const auto local_seed = moved / "machines/local-machine";
    prepare_stopped_machine(local_seed);
    const auto fresh = bind_machine_configuration(moved, profile,
                                                  machine_identity(profile, "local-machine"),
                                                  local_seed, host_program(moved), false, true);
    const auto launch = read_private_json(fresh / "cluster-launch.json");
    require(launch.at("qemu").at("executable") == (moved / engine).string() &&
                    launch.at("graphics").at("angle") == (moved / angle).string(),
            "initial cluster binding used old tools");
    const auto refreshed = ensure_qnx_host_bindings(moved, true);
    require(refreshed.at("qnx_qemu") == (moved / engine).string() &&
                    refreshed.at("graphics") == host_program(moved).string() &&
                    refreshed.at("angle") == (moved / angle).string() &&
                    refreshed.at("factory") == previous.at("factory") &&
                    read_private_json(qnx_host_bindings_path(moved)) == refreshed &&
                    read_private_json(bind(moved)).at("qemu").at("executable") ==
                            refreshed.at("qnx_qemu"),
            "moved installation did not use current factory tools");
}

void exercise(const std::filesystem::path &launcher, bool deps_only) {
    const auto scratch = std::filesystem::canonical(std::filesystem::current_path()) /
                         ".local/work/tmp" / ("qnx-portability-" + random_token());
    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{scratch};

    if (launcher.empty()) {
        relocated_bindings(scratch);

        return;
    }

    const auto root = scratch / "destination";

    ensure_private_directory(root);
    std::filesystem::copy_file(launcher, host_program(root));
    const auto source = scratch / "origin/machine", machine = root / "machines/copied-machine";
    cache_host_tools(root, scratch, !deps_only);
    use_portability_catalogs(root);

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

        // deps writes a command log outside the installation on each run.
        const auto tree = deps_only ? root / ".local/toolchains" : root;

        for (const auto &entry : std::filesystem::recursive_directory_iterator(tree)) {
            files.emplace(entry.path(),
                          entry.is_regular_file()
                                  ? cache_file_identity(entry.path(), entry.hard_link_count())
                                  : Json());
        }

        return files;
    };
    const Check require{"FIXTURE"};

    if (deps_only) {
        const auto deps = [&] {
            const auto result = run({"deps", "--offline"});
            require(result.exit_code == 0, result.output);
        };
        const auto tools = bindings.parent_path();
        const auto sdk_lock = tools / "native-sdk.lock", host_lock = tools / "qnx-host.lock";
        const auto download_lock = tools / "download.lock";
        const std::filesystem::path lockfile = bindings.string() + ".factory.lock";
        const auto reject_deps = [&] {
            const auto before = snapshot();
            const auto result = run({"deps", "--offline"});
            require(result.exit_code != 0 && snapshot() == before,
                    "deps changed an installation with a bad lock");
        };

        for (const auto &path : {lockfile, sdk_lock, host_lock, download_lock}) {
            require(!std::filesystem::exists(path), "unexpected fixture lock");
            write_private_json(path, "foreign");
            reject_deps();
            std::filesystem::remove(path);
        }

        {
            const os::FileLock busy(lockfile, true);
            require(busy.held(), "cold fixture lock");
            reject_deps();
        }
        deps();
        const auto plan = fixture_plan(root);
        // A valid SDK and archive can outlive a missing engine. Do not publish
        // either the engine or its receipt under another owner's factory lock.
        std::filesystem::rename(plan.record, scratch / "prior-record");
        std::filesystem::rename(plan.engine, scratch / "prior-engine");
        std::filesystem::rename(lockfile, scratch / "prior-lock");
        write_private_json(lockfile, "foreign");
        reject_deps();
        std::filesystem::remove(lockfile);
        std::filesystem::rename(scratch / "prior-lock", lockfile);
        const auto known_archive = cache_file_identity(plan.archive);
        deps();
        require(cache_file_identity(plan.archive) == known_archive,
                "deps replaced a valid archive");
        const auto engine = plan.engine / plan.binary, worker = host_program(root);
        const auto angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
        const auto expected = read_private_json(bindings);
        auto installed = cache_file_identity(engine);
        // If installation disappears between the two steps, binding must not reinstall it.
        std::filesystem::rename(plan.record, scratch / "displaced");
        bool missing = false;
        try {
            (void)ensure_qnx_host_bindings(root, QnxEngineMode::Installed);
        } catch (const std::exception &) {
            missing = true;
        }

        require(missing && !std::filesystem::exists(plan.record) &&
                        read_private_json(bindings) == expected,
                "binding replaced a missing installation");
        std::filesystem::rename(scratch / "displaced", plan.record);
        const auto refresh = [&](const Json &stale) {
            const auto bytes = stale.dump(2) + "\n";
            write_private_json_bytes(bindings, bytes);
            const auto backup = bindings.parent_path() /
                                ("portable-host-" + sha256_bytes(bytes) + ".previous.json");
            deps();
            const auto current = read_private_json(bindings);
            require(current == expected && read_private_json_bytes(backup) == bytes &&
                            cache_file_identity(engine) == installed,
                    "deps did not refresh the managed binding in place");
            Json pins = Json::array();

            for (const auto &file :
                 {engine, worker, angle / ("libEGL" + std::string(os::shared_library_suffix)),
                  angle / ("libGLESv2" + std::string(os::shared_library_suffix))}) {
                pins.push_back({{"path", file.string()}, {"sha256", sha256_file(file)}});
            }

            require(current.at("pins") == pins && current.at("qnx_qemu") == engine.string() &&
                            current.at("graphics") == worker.string() &&
                            current.at("angle") == angle.string(),
                    "deps published stale factory roles");
            const auto warm = snapshot();
            deps();
            require(snapshot() == warm, "warm deps changed installed files");
        };
        std::filesystem::rename(worker, scratch / "replacement");
        write_private_json(worker, {{"fixture", "old CLI"}});
        const auto old = ensure_qnx_host_bindings(root, true);
        std::filesystem::rename(scratch / "replacement", worker);
        {
            const os::FileLock lock(bindings.string() + ".factory.lock", true);
            require(lock.held(), "fixture factory lock");
            const auto locked = snapshot();
            const auto result = run({"deps", "--offline"});
            require(result.exit_code != 0 && result.output.find("QNX_HOST") != std::string::npos,
                    "deps bypassed the factory lock: " + result.output);
            require(snapshot() == locked, "locked deps changed installed files");
        }

        // The installer and its separate Installed step must both fail before publishing a
        // replacement or a backup. Exercise a stale binding, not just a warm no-op.
        const auto reject = [&](const std::filesystem::path &file) {
            const auto before = snapshot();
            bool refused = false;
            try {
                (void)ensure_qnx_host_bindings(root, QnxEngineMode::Installed);
            } catch (const std::exception &) {
                refused = true;
            }

            require(refused && snapshot() == before,
                    "Installed accepted or repaired " + file.string());
            const auto result = run({"deps", "--offline"});
            require(result.exit_code != 0 && snapshot() == before &&
                            read_private_json(bindings) == old,
                    "deps accepted or repaired " + file.string());
        };

        if (!std::filesystem::exists(download_lock)) {
            const os::FileLock warm(download_lock, true);
            require(warm.held(), "fixture download lock");
        }

        // A different valid, empty file must not stand in for a held lock.
        for (const auto &path : {lockfile, sdk_lock, host_lock, download_lock}) {
            const auto displaced = scratch / "displaced-lock";
            {
                const InstallationLocks owned(root, InstallationLocks::Scope::deps);
                std::filesystem::rename(path, displaced);
                const os::FileLock replacement(path, true);
                require(replacement.held(), "fixture replacement lock");
                const auto before = snapshot();
                bool refused = false;
                try {
                    owned.before_publish();
                } catch (const std::exception &) {
                    refused = true;
                }

                require(refused && snapshot() == before, "publication accepted a displaced lock");
            }
            std::filesystem::remove(path);
            std::filesystem::rename(displaced, path);
        }

        for (const auto &path : {sdk_lock, host_lock, download_lock}) {
            const auto alias = scratch / "alias";
            std::filesystem::create_hard_link(path, alias);
            reject(path);
            std::filesystem::remove(alias);
            std::filesystem::rename(path, scratch / "valid-lock");
            write_private_json(path, "foreign");
            reject(path);
            std::filesystem::remove(path);
            std::filesystem::rename(scratch / "valid-lock", path);
        }

        for (const auto &path : {sdk_lock, host_lock}) {
            const os::FileLock busy(path, true);
            require(busy.held(), "fixture installation lock");
            reject(path);
        }

        for (const auto &file :
             {sdk_lock, host_lock, download_lock, plan.archive, plan.record / "qnx-host.json",
              plan.record / "files.json", engine, worker,
              angle / ("libEGL" + std::string(os::shared_library_suffix)),
              angle / ("libGLESv2" + std::string(os::shared_library_suffix)), bindings, lockfile}) {
            const auto original = std::filesystem::status(file).permissions();
            std::filesystem::permissions(file, std::filesystem::perms::group_write,
                                         std::filesystem::perm_options::add);
            reject(file);
            std::filesystem::permissions(file, original);
        }

        installed = cache_file_identity(engine);
        const auto egl = angle / ("libEGL" + std::string(os::shared_library_suffix));
        std::filesystem::rename(egl, scratch / "saved-egl");
        write_private_json_bytes(egl, R"("BAD")");
        reject(egl);
        std::filesystem::rename(scratch / "saved-egl", egl);

        std::ofstream(lockfile) << "foreign data";
        reject(lockfile);
        const auto lock_alias = scratch / "lock-alias";
        std::filesystem::create_hard_link(lockfile, lock_alias);
        const auto binding_id = cache_file_identity(bindings);
        const auto lock_id = cache_file_identity(lockfile, 2);
        const auto locked = run({"deps", "--offline"});
        require(locked.exit_code != 0 && cache_file_identity(bindings) == binding_id &&
                        cache_file_identity(lock_alias, 2) == lock_id &&
                        sha256_file(lock_alias) == sha256_bytes("foreign data"),
                "deps used or altered a linked factory lock");
        std::filesystem::remove(lockfile);
        const auto stale_bytes = old.dump(2) + "\n";
        const auto saved = bindings.parent_path() /
                           ("portable-host-" + sha256_bytes(stale_bytes) + ".previous.json");
        write_private_json_bytes(bindings, stale_bytes);
        write_private_json_bytes(saved, stale_bytes);
        std::filesystem::permissions(saved, std::filesystem::perms::all);
        // First recreate the normal empty guard, so a refusal cannot add even a lock file.
        {
            const os::FileLock guard(lockfile, true);
            require(guard.held(), "fixture factory lock");
        }
        reject(saved);
        std::filesystem::permissions(saved, std::filesystem::perms::owner_read |
                                                    std::filesystem::perms::owner_write);
        const auto snapshot_id = cache_file_identity(saved);
        refresh(old);
        require(cache_file_identity(saved) == snapshot_id, "existing snapshot replaced");
        auto moved = expected;
        const auto former = bindings.parent_path() / "former-engine" / plan.binary;
        moved["qnx_qemu"] = former.string();
        moved["pins"][0]["path"] = former.string();
        refresh(moved);
        require(!std::filesystem::exists(former), "refresh recreated the former engine");
        auto conflict = moved;
        conflict["pins"][0] = conflict["pins"][1];
        write_private_json(bindings, conflict);
        const auto before = snapshot();
        const auto rejected = run({"deps", "--offline"});
        require(rejected.exit_code != 0 && rejected.output.find("QNX_HOST") != std::string::npos &&
                        snapshot() == before,
                "deps accepted or replaced conflicting factory roles");
        moved.erase("factory");
        write_private_json(bindings, moved);
        const auto explicit_files = snapshot();
        deps();
        require(snapshot() == explicit_files, "deps changed an explicit binding");
        std::filesystem::rename(bindings, scratch / "explicit");
        std::filesystem::create_symlink(scratch / "absent", bindings);
        const auto linked = run({"deps", "--offline"});
        require(linked.exit_code != 0 && std::filesystem::is_symlink(bindings) &&
                        !std::filesystem::exists(scratch / "absent"),
                "deps followed or replaced a dangling binding");

        return;
    }

    prepare_stopped_machine(source);
    ensure_private_directory(machine.parent_path());
    std::filesystem::copy(source, machine, std::filesystem::copy_options::recursive);
    std::filesystem::remove_all(source);
    const auto pristine = snapshot();
    const auto checked = run({"check", machine.string()});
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

        const bool deps_only = argc == 3 && std::string_view(argv[2]) == "--deps";

        if (argc != 2 && !deps_only) {
            throw VoyemuError("FIXTURE", "test launcher path required");
        }

        exercise(std::string_view(argv[1]) == "--bindings" ? std::filesystem::path{}
                                                           : std::filesystem::canonical(argv[1]),
                 deps_only);

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

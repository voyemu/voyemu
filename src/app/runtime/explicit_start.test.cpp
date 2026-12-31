#include "explicit_start.hpp"
#include "capture_png.hpp"
#include "machine_lock.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "qnx_host.hpp"
#include "session.hpp"
#include <fstream>
#include <future>
#include <iostream>
#include <map>

namespace {
using namespace voyemu;
namespace fs = std::filesystem;
constexpr auto profile = "mock-car";

void require(bool ok, const std::string &message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

// Only the host CLI and runtime_fixture execute. No installed machine, SDK or OEM input.
void publish(const fs::path &seed, std::string_view revision) {
    ensure_private_directory(seed / "android");
    Json boot, images, resources;
    const auto descriptor = [&](const fs::path &file) {
        return Json{{"file", file.lexically_relative(seed).generic_string()},
                    {"bytes", fs::file_size(file)},
                    {"sha256", sha256_file(file)}};
    };

    for (const auto *name :
         {"kernel-ranchu", "ramdisk.img", "advancedFeatures.ini", "build.prop"}) {
        const auto path = seed / "android" / name;
        std::ofstream(path) << (std::string_view(name) == "build.prop"
                                        ? "ro.build.version.incremental=1234\n"
                                        : name);
        boot[name] = sha256_file(path);
    }

    for (const auto *name :
         {"system.img", "vendor.img", "userdata-qemu.img", "encryptionkey.img", "cache.img"}) {
        const auto path = seed / "android" / name;
        std::ofstream(path) << name << revision;
        std::ofstream(seed / "android" / (std::string(name) + ".qcow2"))
                << "owned overlay " << revision;
        images[name] = descriptor(path);
    }

    const auto project =
            fs::canonical(__FILE__).parent_path().parent_path().parent_path().parent_path();
    ensure_private_directory(seed / "ui/wheel");
    ensure_private_directory(seed / "ui/fonts");
    output::write_artifact(
            seed / "ui/splash.png",
            output::png_frame(std::vector<std::uint8_t>(1920 * 720 * 4, 255), 1920, 720));
    write_private_json(seed / "ui/wheel-routes.json", {{"routes", Json::array()}});

    for (const auto *name : {"wheel-hotspots.json", "wheel-left.png", "wheel-right.png"}) {
        fs::copy_file(project / "profiles/common/wheels/free-2021" / name,
                      seed / "ui/wheel" / name);
    }

    for (const auto &entry : fs::directory_iterator(project / "src/app/ui/testdata/fonts")) {
        if (entry.path().extension() == ".ttf") {
            fs::copy_file(entry.path(), seed / "ui/fonts" / entry.path().filename());
        }
    }

    for (const auto &entry : fs::recursive_directory_iterator(seed / "ui")) {
        if (entry.is_regular_file()) {
            const auto file = descriptor(entry.path());
            resources[file.at("file").get<std::string>()] = file;
        }
    }

    const auto archive = sha256_bytes("fixture");
    const Json clean{{"receipt_sha256", archive},
                     {"boot_files", boot},
                     {"files", boot},
                     {"images", {{"system.img", images.at("system.img").at("sha256")}}}};
    const Json android{
            {"package", "system-images;android-28;default;arm64-v8a"},
            {"revision", "1"},
            {"url",
             "https://dl.google.com/android/repository/sys-img/android/arm64-v8a-28_r02.zip"},
            {"sha256", archive},
            {"clean_base", clean}};
    const Json screens = Json::array({{{"role", "primary"},
                                       {"guest", "android"},
                                       {"width", 1920},
                                       {"height", 720},
                                       {"density", 160}},
                                      {{"role", "secondary"},
                                       {"guest", "android"},
                                       {"width", 1920},
                                       {"height", 720},
                                       {"density", 160},
                                       {"xOffset", 1920},
                                       {"yOffset", 0},
                                       {"flag", 1737}}});
    write_private_json(seed / "profile.json", {{"schema", 1},
                                               {"id", profile},
                                               {"title", "Fixture"},
                                               {"platform", "qinggan09"},
                                               {"board", "8155"},
                                               {"displays", screens},
                                               {"android", android},
                                               {"emulator", {{"port", 5660}}}});
    write_private_json(seed / "runtime.json",
                       {{"schema", 1},
                        {"kind", "portable-guest-runtime"},
                        {"profile", profile},
                        {"profile_sha256", sha256_file(seed / "profile.json")},
                        {"scope", "android"},
                        {"cluster_available", false},
                        {"candidate_receipt_sha256", archive},
                        {"resources", resources},
                        {"android",
                         {{"api", 28},
                          {"abi", "arm64-v8a"},
                          {"base_archive_sha256", archive},
                          {"images", images}}}});
}

Json receipts(const fs::path &scope) {
    Json result = Json::object();

    for (const auto &entry : fs::recursive_directory_iterator(scope)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            result[entry.path().lexically_relative(scope).generic_string()] =
                    sha256_file(entry.path());
        }
    }

    return result;
}
} // namespace

int main(int argc, char **argv) try {
    const std::string mode = argc == 5 ? argv[4] : "";

    const bool wine = mode == "wine-route" || mode == "wine-old";

    if (argc != 4 && mode != "resume-hint" && !wine) {
        return 2;
    }

    const auto root = fs::canonical(argv[3]) / ("start-" + random_token());
    auto seed = root / (wine ? "machines/mock-car" : "machines/mock-car-suffix");
    const auto other = root / "outside" / seed.filename();
    const auto fresh = root / "machines/mock-car-route";
    const auto sdk = root / ".local/toolchains/native-sdk";
    const auto cli = root / ("voyemu" + std::string(os::executable_suffix));
    const auto run = [&](const std::string &op, const fs::path &target, bool resume = false) {
        ProcessSpec spec;
        spec.directory = root;
        spec.executable = cli;
        spec.arguments = {op, path_utf8(target.lexically_relative(root)), "--lang=en"};

        if (op == "start" || op == "restart") {
            spec.arguments.insert(spec.arguments.end(),
                                  {"--background", "--network=no", "--cluster=off"});
        }

        if (resume) {
            spec.arguments.push_back("--resume");
        }

        // Each fake SDK publishes one identity; simultaneous machines must not share it.
        spec.environment["VOYEMU_NATIVE_FIXTURE_ROOT"] =
                path_utf8(target == other ? other.parent_path() : root);
        spec.environment["SDL_VIDEO_DRIVER"] = "offscreen";
        spec.environment["SDL_RENDER_DRIVER"] = "software";

        return execute(spec, 45000);
    };
    const auto command = [&](const std::string &op, const fs::path &target) {
        const auto result = run(op, target);
        require(!result.timed_out && result.exit_code == 0,
                op + " " + path_utf8(target) + ": " + result.output);
    };
    try {
        ensure_private_directory(sdk / "emulator");
        fs::copy_file(argv[1], cli);
        fs::copy_file(argv[2],
                      sdk / "emulator" / ("emulator" + std::string(os::executable_suffix)));
        std::ofstream(root / "direct-engine") << "fixture";
        write_private_json(
                qnx_host_bindings_path(root),
                {{"runtime_sdk", {{"sdk_root", path_utf8(sdk)}}}, {"android_port", 5660}});
        publish(seed, wine ? "B" : "A");
        const auto refused = run("start", seed, true);
        require(refused.exit_code == 4 &&
                        refused.output.find("VEHICLE_STARTUP") != std::string::npos &&
                        !fs::exists(seed / ".voyemu-launch.lock"),
                "missing scenario reached physical admission: " + refused.output);
        const auto epoch = [&](const fs::path &target) {
            const auto marker = read_private_json(target / ".voyemu-epoch.json");
            const auto directory = path_from_utf8(marker.at("directory").get<std::string>());
            require_machine_epoch(target, directory);
            const auto scope = directory.parent_path().parent_path();
            const auto active = read_private_json(scope / "active/mock-car.json");
            const auto sha = sha256_file(target / "runtime.json");
            require(active.at("session_id") == marker.at("session_id") &&
                            active.at("directory") == marker.at("directory"),
                    "wrong active session");

            for (const auto &file :
                 {directory / "machine-selection.json", scope / "activation.json"}) {
                const auto pin = read_private_json(file);
                require(pin.at("seed") == path_utf8(target) && pin.at("manifest_sha256") == sha &&
                                pin.at("machine") == path_utf8(target.filename()),
                        "wrong launch binding");
            }

            return directory;
        };

        if (wine) {
            const auto alias = [](const fs::path &path) {
                auto value = path_utf8(path);
                std::replace(value.begin(), value.end(), '/', '\\');

                return "Z:" + value;
            };
            const auto key = [&](std::string_view nonce) {
                return sha256_bytes(Json::array({alias(seed), profile, nonce}).dump());
            };
            const auto runtime = native_runtime_directory(root);
            const auto route = runtime / (".route-" + key("") + ".json");
            const auto canonical = native_machine_directory(root, profile,
                                                            machine_identity(profile, profile));
            const bool routed = mode == "wine-route";
            const auto nonce = random_token();
            const auto base = routed ? runtime / (".run-" + key(nonce)) : canonical;

            if (routed) {
                write_private_json(route, {{"schema", 1}, {"nonce", nonce}});
            } else {
                publish(other, "A");
            }

            const auto digest = sha256_file((routed ? seed : other) / "runtime.json");
            const auto manifest = sha256_file(seed / "runtime.json");
            require((digest == manifest) == routed, "incorrect Wine build control");
            const auto sid = random_token();
            const auto session = base / "sessions" / sid;
            const auto endpoint = "\\\\.\\pipe\\voyemu-" + sid;
            const auto selection = session / "machine-selection.json";
            const Json identity{
                    {"machine", profile}, {"seed", alias(seed)}, {"manifest_sha256", digest}};
            auto activation = identity;
            activation.update(Json{{"schema", 1},
                                   {"kind", "runtime-configuration"},
                                   {"profile", profile},
                                   {"integrity_audited", false}});
            write_private_json(base / "activation.json", activation);
            write_private_json(base / "active/mock-car.json", {{"schema", 1},
                                                               {"profile", profile},
                                                               {"session_id", sid},
                                                               {"directory", alias(session)},
                                                               {"endpoint", endpoint}});
            write_private_json(selection, identity);
            write_private_json(session / "session-owner.json",
                               {{"schema", 1},
                                {"session_id", sid},
                                {"directory", alias(session)},
                                {"origin", "voyemu-native-supervisor"},
                                {"creator_pid", 1}});
            Json terminal{{"schema", 1},
                          {"session_id", sid},
                          {"endpoint", endpoint},
                          {"stopped", false},
                          {"deliveries", {{"qnx", {{"status", "not_started"}}}}}};
            write_private_json(session / "runtime.json", terminal);
            const auto reject = [&] {
                const auto before = receipts(runtime);
                const auto denied = run("start", seed);
                require(denied.exit_code == 4 &&
                                denied.output.find("SESSION_LOCK") != std::string::npos &&
                                !machine_epoch_pending(seed) && receipts(runtime) == before,
                        "foreign history failed to fence start: " + denied.output);
            };
            reject();
            terminal["stopped"] = true;
            write_private_json(session / "runtime.json", terminal);
            auto conflict = identity;
            conflict["manifest_sha256"] = sha256_bytes("different build");
            write_private_json(selection, conflict);
            reject();
            write_private_json(selection, identity);
            {
                const os::FileLock held(base / "active/mock-car.supervisor.lock", true);
                reject();
            }

            {
                const os::FileLock held(base / "active/mock-car.launch.lock", true);
                reject();
            }

            const auto previous = receipts(base);
            command("start", seed);
            const auto chosen = epoch(seed).parent_path().parent_path();
            require(chosen != base && (routed ? chosen == canonical
                                              : path_utf8(chosen.filename()).starts_with(".run-")),
                    "foreign history selected as a binding");
            command("stop", seed);
            require(!machine_epoch_pending(seed) && receipts(base) == previous &&
                            sha256_file(seed / "runtime.json") == manifest &&
                            (!routed || read_private_json(route).at("nonce") == nonce),
                    "local start modified foreign history or manifest");
            fs::remove_all(root);

            return 0;
        }

        if (mode == "resume-hint") {
            cli::Arguments preview;
            preview.root = root;
            preview.profile = profile;
            preview.machine_path = seed;
            preview.machine = machine_identity(profile, path_utf8(seed.filename()));
            const auto hint = cli::explicit_start::route(preview);
            write_private_json(hint, {{"schema", 1}});
            const auto launch = seed / ".voyemu-launch.lock";
            const auto supervisor = seed / ".voyemu-supervisor.lock";
            const auto reject = [&] {
                const auto denied = run("start", seed, true);
                require(denied.exit_code == 4 &&
                                denied.output.find("VEHICLE_STARTUP") != std::string::npos &&
                                !machine_epoch_pending(seed) &&
                                read_private_json(hint) == Json{{"schema", 1}},
                        "malformed hint did not reject resume: " + denied.output);

                for (const auto &entry : fs::directory_iterator(hint.parent_path())) {
                    require(!path_utf8(entry.path().filename()).starts_with(".run-"),
                            "rejected resume left an execution scope");
                }
            };
            reject();
            require(!fs::exists(launch) && !fs::exists(supervisor), "resume created shared locks");
            {
                const MachineLaunchLock held(seed);
                const MachineSupervisorLock guests(seed);
                const auto l = os::owned_file_object(launch, false).object;
                const auto s = os::owned_file_object(supervisor, false).object;
                reject();
                require(l && s && os::owned_file_object(launch, false).object == l &&
                                os::owned_file_object(supervisor, false).object == s,
                        "rejected restore replaced a shared lock");
            }
            command("start", seed);
            const auto session = epoch(seed);
            write_private_json(hint, {{"schema", 1}});
            require(run("start", seed, true).exit_code == 0 && epoch(seed) == session,
                    "malformed hint superseded the live epoch");
            const auto restart = run("restart", seed, true);
            require(restart.exit_code == 4 &&
                            restart.output.find("VEHICLE_STARTUP") != std::string::npos &&
                            epoch(seed) == session,
                    "invalid resume retired the running session: " + restart.output);
            command("stop", seed);
            require(!machine_epoch_pending(seed), "stop left a physical epoch");
            fs::remove_all(root);

            return 0;
        }

        bool failed = false;
        const auto check = [&](bool ok, const std::string &label) {
            if (!ok) {
                std::cerr << "regression: " << label << '\n';
                failed = true;
            }
        };
        const auto api_status = [&](const fs::path &directory, std::string machine = {}) {
            ProcessSpec spec;
            spec.directory = root;
            spec.executable = cli;
            const auto file = root / "request.json";
            Json request{{"schema", 1},
                         {"request_id", random_token()},
                         {"op", "session.status"},
                         {"profile", profile},
                         {"session", {{"id", path_utf8(directory.filename())}}}};

            if (!machine.empty()) {
                request["machine"] = machine;
            }

            write_private_json(file, request);
            spec.arguments = {"test", "--root", path_utf8(root), "--request", path_utf8(file)};
            const auto result = execute(spec, 15000);

            return !result.timed_out && result.exit_code == 0 &&
                   Json::parse(result.output).at("ok") == true;
        };
        publish(other, "B");

        if (!os::host_windows) {
            ensure_private_directory(other.parent_path() / "nested");
            const auto link = seed.parent_path() / "link";
            fs::create_directory_symlink(other.parent_path() / "nested", link);
            const auto result = run("start", link / ".." / seed.filename());
            check(!result.timed_out && result.exit_code != 0 &&
                          result.output.find("MACHINE_PATH") != std::string::npos &&
                          !machine_epoch_pending(seed) && !machine_epoch_pending(other),
                  "link/.. selected another machine");

            if (machine_epoch_pending(seed)) {
                command("stop", seed);
            }
        }

        const auto machines = native_runtime_directory(root);
        std::vector<fs::path> generations;
        std::string previous;

        for (int i = 0; i < 1025; ++i) {
            previous = sha256_bytes(Json::array({path_utf8(seed), profile, previous}).dump());
            generations.push_back(machines / (".run-" + previous));
        }

        ensure_private_directory(generations[1]);
        command("start", seed);
        const auto first_session = epoch(seed);
        require(run("start", seed, true).exit_code == 0 && epoch(seed) == first_session,
                "a repeat tried to restore a scenario instead of reporting the live session");
        require(api_status(first_session), "session.status failed for A");
        const auto a = first_session.parent_path().parent_path();
        command("stop", seed);
        require(!machine_epoch_pending(seed), "unfinished A");
        const auto history = receipts(a);
        const auto old = root / "prior";
        fs::rename(seed, old);
        publish(seed, "B");
        require(sha256_file(seed / "runtime.json") != sha256_file(old / "runtime.json"),
                "unchanged fixture");
        std::cerr << "A stopped; starting B at the same path\n";
        const auto data = fs::path("android/userdata-qemu.img.qcow2");
        const auto layer = sha256_file(seed / data);
        command("start", seed);
        const auto b = epoch(seed);
        require(b.parent_path().parent_path() != a, "reused stale scope");
        const auto reachable = [&](const std::string &op, const std::string &label) {
            const auto result = run(op, seed);
            check(!result.timed_out && result.exit_code == 0 && epoch(seed) == b,
                  label + ": " + op + " " + result.output);
        };
        reachable("start", "gap before G2");
        reachable("status", "gap before G2");
        cli::Arguments args;
        args.root = root;
        args.profile = profile;
        args.machine_path = seed;
        args.machine = machine_identity(profile, path_utf8(seed.filename()));
        const auto route = cli::explicit_start::route(args);
        const auto route_record = read_private_json(route);
        write_private_json(route, {{"schema", 1}, {"nonce", random_token()}});
        reachable("start", "stale route during active epoch");
        reachable("status", "stale route during active epoch");
        write_private_json(route, route_record);
        require(fs::is_empty(generations[1]), "modified unrelated tail");

        for (std::size_t i = 0; i < generations.size(); ++i) {
            if (generations[i] != b.parent_path().parent_path()) {
                ensure_private_directory(generations[i]);
            }

            if (i >= 1023) {
                reachable("start", std::to_string(i + 1));
                reachable("status", std::to_string(i + 1));
            }
        }

        for (const auto &path : generations) {
            if (path != b.parent_path().parent_path()) {
                require(fs::is_empty(path) && fs::remove(path), "changed generation");
            }
        }

        command("status", seed);
        check(api_status(b), "session.status failed for B");
        check(api_status(b, path_utf8(seed.filename())),
              "session.status with selector failed for B");
        require(!api_status(b, "another"), "API accepted wrong selector");
        const auto duplicate = machines / (".run-" + sha256_bytes(random_token()));
        write_private_json(duplicate / "sessions" / b.filename() / "machine-selection.json",
                           read_private_json(b / "machine-selection.json"));
        write_private_json(
                duplicate / "active/mock-car.json",
                read_private_json(b.parent_path().parent_path() / "active/mock-car.json"));
        require(!api_status(b), "API chose an ambiguous session");
        fs::remove_all(duplicate);
        require(epoch(seed) == b, "repeat changed epoch");
        const auto conflict = [&](const fs::path &target, std::string_view code) {
            const auto result = run("start", target);
            require(!result.timed_out && result.exit_code != 0 &&
                            result.output.find(code) != std::string::npos,
                    "expected " + std::string(code) + ": " + result.output);
        };
        const auto selection = b / "machine-selection.json";
        const auto original = read_private_json(selection);
        auto changed = original;
        changed["manifest_sha256"] = sha256_file(old / "runtime.json");
        write_private_json(selection, changed);
        conflict(seed, "SESSION_LOCK");
        write_private_json(selection, original);
        const auto active = b.parent_path().parent_path() / "active/mock-car.json";
        const auto owner = read_private_json(active);
        {
            // A plausible active record and even the right marker are not proof of the endpoint.
            std::atomic<bool> done = false, contacted = false;
            const auto endpoint = private_control_endpoint(random_token());
            ControlServer trap(endpoint, [&](const Json &) {
                contacted = true;

                return Json{{"ok", false}};
            });
            auto serving = std::async(std::launch::async, [&] {
                trap.serve(done);
            });
            auto forged = owner;
            forged["endpoint"] = path_utf8(endpoint);
            write_private_json(active, forged);

            for (const auto *op : {"start", "status", "stop", "restart"}) {
                const auto result = run(op, seed);
                check(!contacted.exchange(false) && !result.timed_out && result.exit_code != 0,
                      std::string(op) + " contacted unverified endpoint or succeeded");
            }

            check(!api_status(b) && !contacted, "session.status contacted unverified endpoint");
            done = true;
            write_private_json(active, owner);
            serving.get();
            require(epoch(seed) == b, "active owner replaced");
        }
        require(sha256_file(other / "runtime.json") == sha256_file(seed / "runtime.json"),
                "same-name machines must have the same manifest");
        std::ofstream(other.parent_path() / "direct-engine") << "fixture";
        const auto saved = root / "saved-overlay";
        fs::rename(seed / data, saved);
        fs::copy_file(saved, seed / data);
        conflict(seed, "MACHINE_DISK_CONFLICT");
        require(epoch(seed) == b, "repeat replaced active epoch");
        fs::remove(seed / data);
        fs::rename(saved, seed / data);
        command("start", seed);
        fs::rename(other / data, saved);
        fs::create_hard_link(seed / data, other / data);
        conflict(other, "MACHINE_DISK_CONFLICT");
        fs::remove(other / data);

        if (!os::host_windows) {
            fs::create_symlink(seed / data, other / data);
            conflict(other, "MACHINE_DISK_CONFLICT");
            fs::remove(other / data);
        }

        fs::rename(saved, other / data);
        require(epoch(seed) == b && !machine_epoch_pending(other), "shared disk admitted");
        command("start", other);
        const auto independent = epoch(other);
        require(independent != b && epoch(seed) == b, "same-name paths collided");
        command("stop", other);
        command("status", seed);
        require(epoch(seed) == b, "stopped another machine");
        ensure_private_directory(generations[1]);
        const auto stopped = run("stop", seed);
        check(!stopped.timed_out && stopped.exit_code == 0,
              "gap before G2: stop " + stopped.output);
        require(fs::is_empty(generations[1]) && fs::remove(generations[1]),
                "stop changed unrelated tail");

        if (machine_epoch_pending(seed)) {
            command("stop", seed);
        }

        command("status", seed);
        require(!machine_epoch_pending(seed) && history == receipts(a),
                "lost history or unfinished B");
        {
            const MachineSupervisorLock busy(seed);
            conflict(seed, "SESSION_LOCK");
        }
        {
            const MachineLaunchLock busy(seed);
            conflict(seed, "SESSION_LOCK");
        }
        command("start", seed);
        const auto next = epoch(seed);
        require(next != b && next.parent_path() == b.parent_path(), "did not reuse stopped B");
        command("restart", seed);
        require(epoch(seed) != next, "restart reused live session");
        command("stop", seed);
        // Missing active with retained history must not erase it or attach by basename.
        fs::remove(active);
        const auto damaged = receipts(active.parent_path().parent_path());
        auto concurrent = std::async(std::launch::async, [&] {
            return run("start", seed);
        });
        const auto first = run("start", seed);
        const auto second = concurrent.get();
        require(!first.timed_out && !second.timed_out &&
                        (first.exit_code == 0 || second.exit_code == 0),
                "no start won: " + first.output + second.output);
        const auto isolated = epoch(seed);
        require(isolated.parent_path() != b.parent_path() &&
                        std::distance(fs::directory_iterator(isolated.parent_path()),
                                      fs::directory_iterator{}) == 1,
                "racing launches created multiple sessions");
        command("stop", seed);
        require(receipts(active.parent_path().parent_path()) == damaged && receipts(a) == history,
                "incomplete predecessor mutated");
        const auto prior = isolated.parent_path().parent_path();
        auto cached = read_private_json(prior / "android-launch.json");
        cached["machine"] = cached["base"] = path_utf8(other / "android");
        write_private_json(prior / "android-launch.json", cached);
        const auto foreign = receipts(prior);
        command("start", seed);
        const auto final = epoch(seed);
        require(final.parent_path() != isolated.parent_path(), "accepted foreign disk binding");
        command("stop", seed);
        require(receipts(prior) == foreign && sha256_file(seed / data) == layer,
                "modified unrelated configuration or lost user data");
        fs::rename(seed / data, saved);
        conflict(seed, "MACHINE_DISK_CONFLICT");
        require(!fs::exists(seed / data), "recreated missing user disk");
        fs::rename(saved, seed / data);
        // Force a replacement between reservation and the child-side storage check. Equal
        // contents and equal manifest digests do not make the replacement the same object.
        {
            args.machine.execution =
                    path_utf8(final.parent_path().parent_path().filename()).substr(5);
            (void)inspect_machine_path(seed, &args.launch_pin.emplace());
            const auto pin = [&] {
                return cli::explicit_start::storage_pin(args, cli::explicit_start::disks(args));
            };
            const MachineLaunchLock launch(seed);
            const auto reserved = pin();
            const auto session = final.parent_path() / random_token();
            ensure_private_directory(session);
            MachineSupervisorLock(seed).reserve(session);
            fs::rename(seed / data, saved);
            fs::copy_file(saved, seed / data);
            require_machine_epoch(seed, session);
            require(reserved != pin(), "disk object replaced without invalidating handoff");
            fs::remove(seed / data);
            fs::rename(saved, seed / data);
            require(reserved == pin(), "original storage pin not restored");
            fs::remove(seed / ".voyemu-epoch.json");
        }
        const auto marker = seed / ".voyemu-epoch.json";

        // No launch or supervisor lock survives an interrupted reservation. The marker alone
        // must still fence both a foreign directory and a new SID beside an old active record.
        for (const auto &unfinished :
             {root / "pending" / random_token(), final.parent_path() / random_token()}) {
            ensure_private_directory(unfinished);
            MachineSupervisorLock(seed).reserve(unfinished);
            const auto before = sha256_file(marker);

            for (const auto *op : {"start", "status", "stop", "restart"}) {
                const auto result = run(op, seed);
                require(!result.timed_out && result.exit_code != 0 &&
                                result.output.find("SESSION_LOCK") != std::string::npos &&
                                before == sha256_file(marker),
                        std::string(op) + " bypassed unfinished epoch: " + result.output);
            }

            fs::remove(marker);
        }

        // Replace the overlay after claim and AVD preparation have begun, before publication.
        fs::rename(seed, root / "previous");
        publish(seed, "race");
        fs::copy_file(seed / data, saved);
        auto launching = std::async(std::launch::async, [&] {
            return run("start", seed);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        fs::path directory;

        while (std::chrono::steady_clock::now() < deadline &&
               launching.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
            if (directory.empty() && fs::exists(marker)) {
                try {
                    directory = path_from_utf8(
                            read_private_json(marker).at("directory").get<std::string>());
                } catch (const std::exception &) {
                    continue; // exclusive marker file may still be in flight
                }
            }

            if (!directory.empty() && fs::exists(directory / "machine-claimed.json") &&
                fs::exists(directory / "avd-home")) {
                fs::rename(saved, seed / data);
                break;
            }
        }

        require(!fs::exists(saved) &&
                        !fs::exists(directory.parent_path().parent_path() / "active/mock-car.json"),
                "missed handoff window");
        const auto race = launching.get();
        check(!race.timed_out && race.exit_code != 0 &&
                      race.output.find("MACHINE_DISK_CONFLICT") != std::string::npos,
              "post-claim replacement: " + race.output);

        if (race.exit_code == 0) {
            check(run("start", seed).exit_code != 0, "repeat after claim replacement succeeded");
            command("stop", seed);
        }

        require(!machine_epoch_pending(seed), "failed handoff retained marker");
        seed = root / "machines/mock-car";
        publish(seed, "A");
        command("start", seed);
        const auto original_scope = epoch(seed).parent_path().parent_path();
        command("stop", seed);
        const auto original_history = receipts(original_scope);
        fs::rename(seed, root / "canonical-prior");
        publish(seed, "B");
        command("start", seed);
        const auto prior_b = epoch(seed);
        const auto scope = prior_b.parent_path().parent_path();
        const auto content = scope / "android";
        const auto expect_disk_conflict = [&](const auto &result, const std::string &label) {
            check(!result.timed_out && result.exit_code != 0 &&
                          result.output.find("MACHINE_DISK_CONFLICT") != std::string::npos,
                  label + " rc=" + std::to_string(result.exit_code) + " " + result.output);
        };
        const auto replace_userdata = [&](const fs::path &sid) {
            fs::rename(seed / data, saved);
            fs::copy_file(saved, seed / data);
            expect_disk_conflict(run("start", seed), "live userdata replacement");
            fs::remove(seed / data);
            fs::rename(saved, seed / data);
            command("start", seed);
            require(epoch(seed) == sid, "live SID changed");
        };
        replace_userdata(prior_b);
        command("stop", seed);

        if (!os::host_windows) {
            const auto alias = content / "system.img.qcow2";
            const auto alternate = root / "alternate-overlay";
            fs::copy_file(alias, alternate);
            fs::create_symlink(alternate, saved);
            const auto current = scope / "active/mock-car.json";
            const auto previous_active = read_private_json(current);
            const auto previous_identity = read_private_json(root / "identity.json");
            auto starting = std::async(std::launch::async, [&] {
                return run("start", seed);
            });
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            fs::path claimed;

            while (std::chrono::steady_clock::now() < until &&
                   starting.wait_for(std::chrono::microseconds(100)) != std::future_status::ready) {
                if (claimed.empty()) {
                    try {
                        claimed = path_from_utf8(read_private_json(seed / ".voyemu-epoch.json")
                                                         .at("directory")
                                                         .get<std::string>());
                    } catch (const std::exception &) {
                        continue;
                    }
                }

                if (fs::exists(claimed / "machine-claimed.json") &&
                    fs::exists(claimed / "avd-home/prepared-inputs.json")) {
                    fs::rename(saved, alias);
                    break;
                }
            }

            require(!fs::exists(saved) && fs::equivalent(alternate, alias) &&
                            !read_private_json(claimed / "session-owner.json")
                                     .contains("android_processes") &&
                            read_private_json(current) == previous_active,
                    "missed prepared alias window");
            const auto result = starting.get();
            expect_disk_conflict(result, "prepared alias replacement");

            if (result.exit_code == 0) {
                const auto paths = read_private_json(root / "emulator-paths.json");
                require(paths.at("avd_content") == path_utf8(content) &&
                                paths.at("datadir") == path_utf8(content) &&
                                read_private_json(root / "identity.json").at("pid") ==
                                        read_private_json(claimed / "session-owner.json")
                                                .at("android_processes")
                                                .at("sdk_pid"),
                        "fixture did not receive substituted path");
                expect_disk_conflict(run("start", seed), "repeat with substituted alias");
                command("stop", seed);
            } else {
                require(read_private_json(root / "identity.json") == previous_identity &&
                                read_private_json(current) == previous_active,
                        "fixture started or active changed on rejection");
            }

            require(!machine_epoch_pending(seed), "alias rejection leaked reservation");
            fs::remove(alias);
            fs::create_symlink(seed / "android/system.img.qcow2", alias);
        }

        command("start", seed);
        const auto before_restart = epoch(seed);
        command("restart", seed);
        const auto restarted = epoch(seed);
        require(restarted != before_restart, "restart kept SID");
        check(read_private_json(restarted / "machine-selection.json").contains("launch_storage"),
              "restart lost storage pin");
        replace_userdata(restarted);
        const auto launch_spec =
                read_private_json(restarted.parent_path().parent_path() / "android-launch.json");
        const auto locator = restarted / "avd-home" /
                             (launch_spec.at("avd_name").get<std::string>() + ".ini");
        fs::rename(locator, saved);
        fs::copy_file(saved, locator);
        std::ofstream(locator, std::ios::app)
                << "path=" << path_utf8(original_scope / "android") << '\n';
        expect_disk_conflict(run("start", seed), "redirected AVD locator");
        fs::remove(locator);
        fs::rename(saved, locator);

        if (!os::host_windows) {
            for (const auto *name : {"system.img", "vendor.img", "system.img.qcow2",
                                     "vendor.img.qcow2", "encryptionkey.img"}) {
                const auto link = restarted.parent_path().parent_path() / "android" / name;
                fs::rename(link, saved);
                fs::copy_file(saved, link);
                expect_disk_conflict(run("start", seed), name);
                fs::remove(link);
                fs::rename(saved, link);
            }
        }

        command("start", seed);
        require(epoch(seed) == restarted, "lost restarted SID");
        command("stop", seed);
        args.machine_path = seed;
        const auto hint = cli::explicit_start::route(args);
        write_private_json(hint, {{"schema", 1}});
        const auto last_scope = restarted.parent_path().parent_path();
        const auto stopped_history = receipts(last_scope);
        {
            const MachineSupervisorLock busy(seed);
            conflict(seed, "SESSION_LOCK");
        }

        for (const auto *op : {"stop", "restart"}) {
            const auto denied = run(op, seed);
            require(!denied.timed_out && denied.exit_code != 0 &&
                            denied.output.find("SESSION_LOCK") != std::string::npos &&
                            !machine_epoch_pending(seed),
                    "invalid route granted lifecycle authority");
        }

        // A stopped machine may legitimately acquire a new layer between launches.
        fs::rename(seed / data, saved);
        fs::copy_file(saved, seed / data);
        const auto recovered = run("start", seed);
        check(!recovered.timed_out && recovered.exit_code == 0,
              "incomplete route: " + recovered.output);
        fs::path stopped_scope;

        if (recovered.exit_code == 0) {
            require(epoch(seed).parent_path().parent_path() != last_scope, "reused unknown scope");
            stopped_scope = epoch(seed).parent_path().parent_path();
            command("stop", seed);
        }

        require(!machine_epoch_pending(seed) && receipts(last_scope) == stopped_history &&
                        receipts(original_scope) == original_history && receipts(a) == history,
                "damaged canonical history");
        // A route unreadable by format or size is stale data, never a verdict. The 4096-byte
        // read limit stays and no ownership or path check gains an exception here.
        const auto pad_hint = [&](const fs::path &file, std::size_t bytes) {
            require(bytes > 12, "hint padding");
            std::ofstream(file, std::ios::binary | std::ios::trunc)
                    << "{\"schema\":1}" << std::string(bytes - 12, ' ');
            fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write,
                            fs::perm_options::replace);
        };
        const auto json_nonce = [&](const fs::path &file) {
            const auto record = read_private_json(file);
            const auto nonce = record.at("nonce").get<std::string>();
            require(record.at("schema") == 1 && hex_text(nonce, 32), "unusable route record");

            return nonce;
        };
        std::map<fs::path, Json> retired;

        if (!stopped_scope.empty()) {
            retired[stopped_scope] = receipts(stopped_scope);
        }

        for (const auto bytes : {std::size_t(4096), std::size_t(4097), std::size_t(1) << 20}) {
            const auto label = "route " + std::to_string(bytes) + " bytes";
            pad_hint(hint, bytes);

            for (const auto *op : {"stop", "restart"}) {
                const auto denied = run(op, seed);
                require(!denied.timed_out && denied.exit_code != 0 &&
                                denied.output.find("SESSION_LOCK") != std::string::npos &&
                                !machine_epoch_pending(seed),
                        label + " granted lifecycle authority: " + denied.output);
            }

            if (bytes == 4097) {
                {
                    const MachineSupervisorLock busy(seed);
                    conflict(seed, "SESSION_LOCK");
                }
                {
                    const MachineLaunchLock busy(seed);
                    conflict(seed, "SESSION_LOCK");
                }
            }

            const auto joined = run("start", seed);
            require(!joined.timed_out && joined.exit_code == 0,
                    label + " blocked start: " + joined.output);
            const auto fresh_scope = epoch(seed).parent_path().parent_path();
            require(retired.find(fresh_scope) == retired.end() && fresh_scope != stopped_scope,
                    label + " reused an unprovable scope");
            const auto nonce = json_nonce(hint);
            pad_hint(hint, 4097);
            const auto live_repeat = run("start", seed);
            require(!live_repeat.timed_out && live_repeat.exit_code == 0 &&
                            epoch(seed).parent_path().parent_path() == fresh_scope,
                    "live repeat with " + label + ": " + live_repeat.output);
            write_private_json(hint, {{"schema", 1}, {"nonce", nonce}});
            command("stop", seed);
            const auto rejoined = run("start", seed);
            require(!rejoined.timed_out && rejoined.exit_code == 0 &&
                            epoch(seed).parent_path().parent_path() == fresh_scope,
                    "republished route lost the stopped scope: " + rejoined.output);
            command("stop", seed);
            require(json_nonce(hint) == nonce, "route rewritten by a repeat");

            if (!stopped_scope.empty()) {
                retired[stopped_scope] = receipts(stopped_scope);
            }

            stopped_scope = fresh_scope;

            for (const auto &[scope, snapshot] : retired) {
                require(receipts(scope) == snapshot, label + " changed a retired scope");
            }
        }

        require(receipts(a) == history && receipts(original_scope) == original_history &&
                        receipts(last_scope) == stopped_history && !machine_epoch_pending(seed),
                "unreadable route damaged history");
        // The same boundary applies to a machine with no execution area yet.
        {
            publish(fresh, "A");
            args.machine_path = fresh;
            const auto fresh_hint = cli::explicit_start::route(args);

            for (const auto bytes : {std::size_t(4096), std::size_t(4097), std::size_t(1) << 20}) {
                pad_hint(fresh_hint, bytes);
                const auto joined = run("start", fresh);
                require(!joined.timed_out && joined.exit_code == 0,
                        "fresh start with route " + std::to_string(bytes) +
                                " bytes: " + joined.output);
                (void)json_nonce(fresh_hint);
                command("stop", fresh);
            }
        }
        require(!failed, "public CLI regressions");
        fs::remove_all(root);

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        bool idle = true;

        for (const auto &target : {seed, other, fresh}) {
            try {
                if (machine_epoch_pending(target)) {
                    const auto stopped = run("stop", target);

                    if (stopped.timed_out || stopped.exit_code != 0 ||
                        machine_epoch_pending(target)) {
                        idle = false;
                    }
                }
            } catch (const std::exception &failure) {
                std::cerr << failure.what() << '\n';
                idle = false;
            }
        }

        if (idle) {
            fs::remove_all(root);
        }

        return 1;
    }
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

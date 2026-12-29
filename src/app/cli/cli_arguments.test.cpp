#include "cli_arguments.hpp"
#include "android_engine.hpp"
#include "help.hpp"
#include "os/path_encoding.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "qnx_interguest_contract.hpp"
#include "start_machine_identity.hpp"
#include <cassert>
#include <cstdlib>
#include <exception>
#include <iostream>
using namespace voyemu;

// Syntax and duplicate errors precede command scope, even for status.
static std::string_view option_error(bool status, std::string_view first, std::string_view last) {
    if (first == "--network=") {
        return "--network requires yes or no";
    }

    if (first.starts_with("--network=") && last.starts_with("--network=")) {
        return "duplicate --network";
    }

    if (first.starts_with("--microphone=") && last.starts_with("--microphone=")) {
        return "duplicate --microphone";
    }

    if (first == "--resume" && last == first) {
        return "duplicate --resume";
    }

    if (last == "--network=bad") {
        return "--network requires yes or no";
    }

    if (last == "--microphone=bad") {
        return "--microphone requires yes or no";
    }

    if (last == "--seconds") {
        return "missing --seconds";
    }

    if (!status) {
        return first == "--cluster=off" && last == "--multimedia=off"
                       ? "cluster and multimedia cannot both be off"
                       : "";
    }

    if (first == "--cluster=off" || last == "--multimedia=off") {
        return "subsystem selection requires start, restart or build";
    }

    if (first == "--background") {
        return "launch options require start or restart";
    }

    if (first.starts_with("--network=") || last == "--network=yes") {
        return "--network requires start or restart";
    }

    if (first.starts_with("--microphone=") || last == "--microphone=no") {
        return "--microphone requires start or restart";
    }

    return first == "--resume" || last == "--resume" ? "--resume is only valid for start/restart"
                                                     : "";
}

static void option_pairs(const auto &parse, const std::string &machine) {
    unsigned accepted = 0, rejected = 0;

    for (const std::string command : {"start", "restart", "status"}) {
        for (const std::string first :
             {"", "--network=yes", "--network=no", "--network=", "--microphone=yes",
              "--microphone=no", "--resume", "--background", "--cluster=off"}) {
            for (const std::string last :
                 {"", "--network=bad", "--network=yes", "--microphone=no", "--microphone=bad",
                  "--resume", "--seconds", "--multimedia=off"}) {
                std::vector<std::string> args{command, machine};

                if (!first.empty()) {
                    args.push_back(first);
                }

                if (!last.empty()) {
                    args.push_back(last);
                }

                const auto error = option_error(command == "status", first, last);
                try {
                    const auto r = parse(args);

                    if (error.empty() &&
                        r.network == (command != "status" && first != "--network=no") &&
                        r.network_explicit ==
                                (first.starts_with("--network=") || last == "--network=yes") &&
                        r.microphone == (first == "--microphone=yes") &&
                        r.microphone_explicit ==
                                (first.starts_with("--microphone=") || last == "--microphone=no") &&
                        r.resume == (first == "--resume" || last == "--resume") &&
                        r.background == (first == "--background") && !r.cluster &&
                        r.cluster_explicit == (first == "--cluster=off") &&
                        r.multimedia == (last != "--multimedia=off") &&
                        r.multimedia_explicit == (last == "--multimedia=off")) {
                        ++accepted;
                        continue;
                    }
                } catch (const VoyemuError &e) {
                    if (!error.empty() && e.what() == "CLI_ARGUMENT: " + std::string(error)) {
                        ++rejected;
                        continue;
                    }

                    std::cerr << e.what() << '\n';
                }

                throw std::runtime_error("unexpected option result: " + command + " " + first +
                                         " " + last);
            }
        }
    }

    assert(accepted == 69 && rejected == 147);
}

int main(int argc, char **argv) try {
    assert(argc == 2);
    const auto root = std::filesystem::canonical(argv[1]) / ("cli-arguments-" + random_token());
    // Parsing never reads profiles/, so a synthetic identifier stands for any profile.
    const std::string profile = "synthetic-profile";

    // An obsolete build directory must not mask the enclosing source checkout.
    const auto checkout = root / "checkout";
    ensure_private_directory(checkout / "profiles");
    ensure_private_directory(checkout / "src/app");

    for (const auto *marker : {"work", "machines", "toolchains", "build"}) {
        const auto installation = checkout / marker;
        ensure_private_directory(installation / ".local" / marker);
        const auto launcher = installation / "voyemu";
        std::vector<std::string> words{launcher.string(), "list"};
        char *arguments[] = {words[0].data(), words[1].data()};
        const auto selected = cli::parse(2, arguments, launcher).root;
        assert(selected == (std::string_view(marker) == "build" ? checkout : installation));
    }

    ensure_private_directory(root / ".local/machines");
    const auto machine = root / "machines" / profile;
    ensure_private_directory(machine);
    write_private_json(machine / "runtime.json",
                       {{"schema", 1}, {"kind", "portable-guest-runtime"}, {"profile", profile}});
    const auto variant = root / "machines/variant";
    ensure_private_directory(variant);
    write_private_json(variant / "runtime.json", read_private_json(machine / "runtime.json"));
    const auto executable = root / ("voyemu" + std::string(voyemu::os::executable_suffix));
    auto parse = [&](std::vector<std::string> words) {
        words.insert(words.begin(), executable.string());
        std::vector<char *> pointers;

        for (auto &word : words) {
            pointers.push_back(word.data());
        }

        return cli::parse(static_cast<int>(pointers.size()), pointers.data(), executable);
    };
    option_pairs(parse, machine.string());
    auto reject = [&](std::vector<std::string> words, const char *code) {
        bool failed = false;
        try {
            parse(std::move(words));
        } catch (const std::exception &error) {
            failed = std::string(error.what()).starts_with(code);
        }

        assert(failed);
    };

    for (const auto *command : {"start", "restart", "status", "stop", "check", "patch"}) {
        std::vector<std::string> words{command, machine.string()};

        if (std::string(command) == "patch") {
            words.insert(words.end(), {"--values", "{\"speed\":80}"});
        }

        const auto result = parse(words);
        assert(result.command == command && result.profile == profile &&
               result.machine.name == profile && result.machine.selected &&
               result.machine_path == machine && result.root == root);
        reject({command}, "MACHINE_PATH:");
        reject({command, machine.string(), variant.string()}, "MACHINE_PATH:");

        for (const auto *flag : {"--profile", "--machine", "--root"}) {
            reject({command, machine.string(), flag, "other"}, "CLI_ARGUMENT:");
        }
    }

    for (const auto *action : {"snapshot", "restore"}) {
        const auto result = parse({"machine", action, variant.string(), "--name", "baseline-1"});
        assert(result.command == action && result.machine.name == "variant" &&
               result.machine.selected && result.machine_path == variant &&
               result.snapshot_name == "baseline-1");
        reject({"machine", action, variant.string()}, "CLI_ARGUMENT:");
        reject({"machine", action, "--name", "baseline-1"}, "MACHINE_PATH:");
        reject({"machine", action, variant.string(), "--name", "baseline-1", "--name", "other"},
               "CLI_ARGUMENT:");

        for (const auto *name : {"../baseline", "Baseline", "baseline."}) {
            reject({"machine", action, variant.string(), "--name", name}, "CLI_ARGUMENT:");
        }
    }

    reject({"machine", "unknown"}, "CLI_COMMAND:");
    const auto external = root / "outside machines/arbitrary-seed";
    ensure_private_directory(external);
    write_private_json(external / "runtime.json", read_private_json(machine / "runtime.json"));
    const auto relative = parse(
            {"status", external.lexically_relative(std::filesystem::current_path()).string()});
    assert(relative.machine_path == external &&
           relative.machine.name == external.filename().string());
    const auto mixed = root / u8"Путь 中文 🚗";
    const auto seed = mixed / "machines" / profile;
    ensure_private_directory(seed);
    write_private_json(seed / "runtime.json", read_private_json(machine / "runtime.json"));
    const auto session = mixed / "session";
    const auto start =
            parse({"_start", "--root", path_utf8(mixed), "--profile", profile, path_utf8(seed)});
    const auto supervisor = parse({"_supervise", "--root", path_utf8(mixed), "--profile", profile,
                                   "--session", path_utf8(session)});
    assert(start.root == mixed && start.machine_path == seed && start.machine.name == profile);
    assert(supervisor.root == start.root && supervisor.session == session);
    Json status = Json::object();
    append_start_machine_identity(status, {}, machine_identity(profile, ""), seed);
    assert(status.at("machine_seed") == path_utf8(seed.lexically_normal()));
    assert(machine_session_matches(mixed, {seed, profile}, Json::parse(status.dump())));
    const MachinePathSelection canonical{machine, profile}, other{variant, profile};
    assert(machine_selector_matches(root, canonical, "") &&
           machine_selector_matches(root, canonical, profile) &&
           !machine_selector_matches(root, canonical, "foreign"));
    const Json canonical_api{{"machine", profile}, {"machine_seed", machine.string()}};
    assert(machine_session_matches(root, canonical, canonical_api) &&
           machine_session_matches(root, canonical, Json::object()) &&
           !machine_session_matches(root, other, canonical_api) &&
           !machine_session_matches(root, other, Json::object()));
    assert(!machine_session_matches(root, canonical, Json{{"machine", profile}}));
    assert(!parse({"start", machine.string()}).verbose);
    assert(parse({"start", machine.string(), "--verbose"}).verbose);
    reject({"start", machine.string(), "--verbose", "--verbose"}, "CLI_ARGUMENT:");
    reject({"status", machine.string(), "--verbose"}, "CLI_ARGUMENT:");
    reject({"stop", machine.string(), "--verbose"}, "CLI_ARGUMENT:");
    assert(parse({"restart", machine.string(), "--verbose"}).verbose);
    assert(parse({"deps", "--verbose"}).verbose);
    assert(parse({"build", profile, "--verbose", "--source=update.zip"}).verbose);
    const auto selected = parse({"start", variant.string(), "--cluster=on", "--multimedia=off"});
    assert(selected.machine.name == "variant" && selected.cluster && !selected.multimedia);
    const auto media = parse({"restart", machine.string(), "--cluster=off", "--multimedia=on"});
    assert(!media.cluster && media.multimedia);
    reject({"start", machine.string(), "--cluster=off", "--multimedia=off"}, "CLI_ARGUMENT:");

    for (const auto *flag :
         {"--cluster=maybe", "--multimedia=false", "--with-cluster", "--no-cluster"}) {
        reject({"start", machine.string(), flag}, "CLI_ARGUMENT:");
    }

    reject({"start", machine.string(), "--cluster=on", "--cluster=off"}, "CLI_ARGUMENT:");
    reject({"status", machine.string(), "--background"}, "CLI_ARGUMENT:");
    reject({"check", machine.string(), "--seconds", "2"}, "CLI_ARGUMENT:");

    for (const std::string command : {"start", "restart"}) {
        for (const bool resume : {false, true}) {
            std::vector<std::string> launch{command, machine.string()};

            if (resume) {
                launch.push_back("--resume");
            }

            auto explicit_launch = launch;
            explicit_launch.push_back("--network=no");
            Json specification{{"network", android_network_contract()}};
            const auto backend = [&](const auto &options, bool enabled) {
                apply_android_network(specification, options.network);
                const auto outbound = specification.contains("network");
                auto args = android_sdk_network_arguments(outbound);
                append_android_wan(args, outbound);
                assert(outbound == enabled);
                assert(std::count(args.begin(), args.end(), "restrict=on") == int(!enabled));
                assert(std::count(args.begin(), args.end(), "user,id=voyemu-wan") == int(enabled));

                return args;
            };
            backend(parse(explicit_launch), false);
            const auto defaults = parse(launch);
            explicit_launch.back() = "--network=yes";
            assert(defaults.network && !defaults.network_explicit);
            const auto restored_args = backend(defaults, true);
            assert(restored_args == backend(parse(explicit_launch), true));
        }
    }

    assert(start.network && supervisor.network);
    assert(!parse({"_supervise", "--root", path_utf8(mixed), "--profile", profile, "--session",
                   path_utf8(session), "--network=no"})
                    .network);
    const auto build = parse({"build", profile, "--source=" + path_utf8(mixed)});
    assert(build.source == path_utf8(mixed));
    reject({"start", machine.string(), "--network=maybe"}, "CLI_ARGUMENT:");
    reject({"start", machine.string(), "--network="}, "CLI_ARGUMENT:");
    reject({"start", machine.string(), "--network", "yes"}, "CLI_ARGUMENT:");
    reject({"status", machine.string(), "--network=no"}, "CLI_ARGUMENT:");
    const auto off = parse({"start", machine.string(), "--network=no"});
    assert(off.network_explicit);

    for (const bool enabled : {true, false}) {
        const Json live{{"network", enabled}};
        cli::check_live_network(parse({"start", machine.string()}), live);
        const auto explicit_start =
                parse({"start", machine.string(), enabled ? "--network=yes" : "--network=no"});
        cli::check_live_network(explicit_start, live);

        for (const auto &status :
             {Json{{"network", !enabled}}, Json::object(), Json{{"network", nullptr}}}) {
            try {
                cli::check_live_network(explicit_start, status);
                assert(false);
            } catch (const cli::LocalizedError &error) {
                assert(error.code() == "MACHINE_SCOPE");
            }
        }
    }

    reject({"start", machine.string(), "--network=yes", "--network=no"}, "CLI_ARGUMENT:");
    assert(!parse({"start", machine.string()}).microphone);
    assert(parse({"start", machine.string(), "--microphone=yes"}).microphone);
    assert(parse({"restart", machine.string(), "--microphone=yes"}).microphone);
    reject({"start", machine.string(), "--microphone=on"}, "CLI_ARGUMENT:");
    reject({"start", machine.string(), "--microphone", "yes"}, "CLI_ARGUMENT:");
    reject({"status", machine.string(), "--microphone=yes"}, "CLI_ARGUMENT:");
    reject({"start", machine.string(), "--microphone=yes", "--microphone=no"}, "CLI_ARGUMENT:");
    const auto silent_microphone = parse({"start", machine.string(), "--microphone=no"});
    assert(silent_microphone.microphone_explicit && !silent_microphone.microphone);

    for (const auto *command : {"build", "export"}) {
        if (std::string(command) == "export") {
            assert(parse({command, profile, "--source=adb", "--offline",
                          "--output=" + root.string()})
                           .offline);
        } else {
            assert(parse({command, profile, "--source=adb", "--offline"}).offline);
        }

        reject({command}, "PROFILE_NAME:");
        reject({command, profile}, "CLI_ARGUMENT:");
        reject({command, profile, "machines/nested/second"}, "CLI_ARGUMENT:");
        reject({command, profile, "--source=adb", "--serial", "vehicle-123"}, "CLI_ARGUMENT:");
        reject({"build", profile, "--source=adb", "--output", root.string()}, "CLI_ARGUMENT:");
        reject({"export", profile, "--source=adb"}, "CLI_ARGUMENT:");
    }

    // The removed fetch takes any arguments and validates nothing; main reports its
    // replacement and imports or builds nothing.
    assert(parse({"fetch"}).command == "fetch");
    assert(parse({"fetch", profile}).command == "fetch");
    assert(parse({"fetch", profile, "--source=adb"}).command == "fetch");
    assert(parse({"fetch", profile, "--serial", "vehicle-123"}).command == "fetch");
    assert(parse({"fetch", profile, "--bogus"}).command == "fetch");
    assert(parse({"fetch", "--help"}).command == "fetch");

    const auto archive = root / "owner update.zip";
    const auto source = "--source=" + archive.string();
    // --source stays the raw text the user gave: relative paths, home shorthand and links
    // resolve when the command reads its source, not while parsing.
    const auto fetched = [&](const std::string &value) {
        return parse({"build", profile, "--source=" + value}).source;
    };
    const auto saved_directory = std::filesystem::current_path();
    ensure_private_directory(root / "downloads");
    std::filesystem::current_path(root / "downloads");
    assert(fetched("owner update.zip") == "owner update.zip");
    assert(fetched("../owner update.zip") == "../owner update.zip");
    assert(fetched("nested/../owner.zip") == "nested/../owner.zip");
    assert(parse({"build", profile, "--source=adb"}).source == "adb");
    reject({"build", profile, "--source="}, "CLI_ARGUMENT:");
    reject({"build", profile, "--source", "adb"}, "CLI_ARGUMENT:");
    reject({"build", profile, source, "--source=adb"}, "CLI_ARGUMENT:");
    assert(parse({"build", profile, source}).source == archive.string());
    assert(parse({"export", profile, source, "--output=" + root.string()}).export_output == root);
    reject({"build", profile, source, "--output=" + root.string()}, "CLI_ARGUMENT:");
    reject({"export", profile, "--source=adb"}, "CLI_ARGUMENT:");
    reject({"export", profile, source}, "CLI_ARGUMENT:");
    const auto relative_tools =
            parse({"build", "free-11-chinese-20260731-7.3.1", "--reuse-qnx", "../acceptance.json",
                   "--reuse-qnx-sha256", std::string(64, 'a'), "--source=update.zip"});
    assert(relative_tools.reuse_qnx == root / "acceptance.json");
    assert(parse({"start", machine.string(), "--provider", "provider.json"}).providers ==
           std::vector<std::filesystem::path>{root / "downloads/provider.json"});
    assert(parse({"test", "--request", "request.json"}).request_file ==
                   root / "downloads/request.json" &&
           parse({"test", "--request", "-"}).request_file == "-");
    std::filesystem::current_path(saved_directory);
    const char *home_variable = voyemu::os::host_windows ? "USERPROFILE" : "HOME";
    const auto *saved_home = std::getenv(home_variable);
    const std::string previous_home = saved_home ? saved_home : "";
    const auto set_home = [&](const std::string &value) {
        voyemu::os::set_environment_variable(home_variable, value);
    };
    set_home(root.string());
    assert(parse({"build", profile, "--source=~/owner update.zip"}).source == "~/owner update.zip");
    set_home("relative-home");
    // A relative home keeps --source as its raw text; the source resolution reports it.
    assert(parse({"build", profile, "--source=~/owner update.zip"}).source == "~/owner update.zip");
    set_home(previous_home);
    const auto real = root / "real";
    ensure_private_directory(real);
    write_private_json(real / "owner.zip", Json::object());
    std::filesystem::create_directory_symlink(real, root / "linked");
    assert(cli::local_state(root) && !cli::local_state(real));
    ensure_private_directory(real / ".local/profiles");
    assert(!cli::local_state(real));

    if (os::platform_name == "macOS") {
        set_home((root / "linked").string());
        const auto fallback = real / "Library/Application Support/Voyemu";
        assert(cli::macos_installation_root().empty() && !std::filesystem::exists(fallback));
        ensure_private_directory(fallback / "profiles");
        assert(cli::macos_installation_root().empty());
        write_private_json(host_program(fallback), Json::object());
        assert(cli::macos_installation_root() == fallback);
        set_home(previous_home);
    }

    std::filesystem::create_directory_symlink(real, root / "profiles");
    reject({"list"}, "STATE_PATH:");
    std::filesystem::remove(root / "profiles");
    assert(parse({"build", profile, "--source=" + (root / "linked").string(), "--target=x86"})
                   .source == (root / "linked").string());
    // The kit classification below exercises the same path semantics without --source.

    const auto nested_source = [&](const std::string &value) {
        return parse({"build", profile, "--source=" + value}).source;
    };
    assert(nested_source((root / "linked/owner.zip").string()) ==
           (root / "linked/owner.zip").string());
    assert(nested_source((root / "linked/absent.zip").string()) ==
           (root / "linked/absent.zip").string());

    // Creating a file symbolic link needs a privilege on Windows.
    if (!voyemu::os::host_windows) {
        std::filesystem::create_symlink(real / "owner.zip", root / "linked.zip");
        assert(nested_source((root / "linked.zip").string()) == (root / "linked.zip").string());
    }

    for (const auto &options : std::vector<std::vector<std::string>>{
                 {"deps", profile, source},
                 {"deps", profile, "--source=adb"},
                 {"start", machine.string(), "--source=adb"},
                 {"build", profile, "--output", root.string()},
                 {"export", profile, source, "--output"},
         }) {
        reject(options, "CLI_ARGUMENT:");
    }

    const auto destination = root / "machines/second-build";

    for (const auto &path : {std::string("machines/second-build"), destination.string()}) {
        const auto result = parse(
                {"build", profile, path, "--cluster=off", "--offline", "--source=update.zip"});
        assert(result.profile == profile && result.machine.name == "second-build" &&
               result.machine_path.empty() && !result.cluster && result.offline);
    }

    const auto unnamed_build = parse({"build", profile, "--source=update.zip"});
    assert(unnamed_build.machine.name == profile && !unnamed_build.machine.selected &&
           unnamed_build.machine.selector().empty());
    assert(parse({"build", profile, "--target=x86", "--source=update.zip"}).build_target == "x86");
    assert(parse({"build", "--target=arm", profile, "machines/second-build", "--source=update.zip"})
                   .build_target == "arm");
    // Any name the profile declares selects a target; the profile decides which exist.
    assert(parse({"deps", profile, "--target=synthetic-target"}).build_target ==
           "synthetic-target");
    reject({"build", profile, "--target="}, "CLI_ARGUMENT:");
    reject({"build", profile, "--target=../escape"}, "CLI_ARGUMENT:");
    reject({"build", profile, "--target=x86", "--target=arm"}, "CLI_ARGUMENT:");
    // The removed fetch accepts any option and validates nothing.
    assert(parse({"fetch", profile, "--target=x86"}).command == "fetch");

    for (const auto &path : {machine.string(), variant.string(), (root / "outside-new").string(),
                             std::string("machines/nested/new"), std::string("machines/../escape"),
                             std::string("machines/second-build/")}) {
        reject({"build", profile, path, "--source=update.zip"}, "CLI_ARGUMENT:");
    }

    // An existing machine is named as such; only build --force selects it.
    reject({"build", profile, variant.string(), "--source=update.zip"},
           ("CLI_ARGUMENT: machine " + progress::path_text(variant) + " already exists.").c_str());
    const auto update = parse({"build", profile, variant.string(), "--force", "--cluster=off",
                               "--source=update.zip"});
    assert(update.force_existing && update.machine.name == "variant" &&
           !parse({"build", profile, "--source=update.zip"}).force_existing);
    reject({"start", machine.string(), "--force"}, "CLI_ARGUMENT:");
    reject({"build", profile, destination.string(), "machines/third-build", "--source=update.zip"},
           "CLI_ARGUMENT:");
    reject({"build", profile, destination.string(), "--machine", "second-build",
            "--source=update.zip"},
           "CLI_ARGUMENT:");
    const auto linked_destination = root / "machines/linked-build";
    std::filesystem::create_directory_symlink(external, linked_destination);
    reject({"build", profile, linked_destination.string(), "--source=update.zip"}, "CLI_ARGUMENT:");
    std::filesystem::remove(linked_destination);
    const auto saved_machines = root / "saved-machines";
    std::filesystem::rename(root / "machines", saved_machines);
    std::filesystem::create_directory_symlink(external, root / "machines");
    reject({"build", profile, "machines/second-build"}, "CLI_ARGUMENT:");
    std::filesystem::remove(root / "machines");
    std::filesystem::rename(saved_machines, root / "machines");
    assert(cli_help().find("build PROFILE [MACHINE_PATH]") != std::string_view::npos);
    assert(cli_help().find("build-finalize") == std::string_view::npos);
    // No profile is a default: deps without one installs only the tools, and the internal
    // commands require theirs.
    const auto tools = parse({"deps"});
    assert(tools.command == "deps" && tools.profile.empty() && !tools.profile_explicit);
    assert(parse({"deps", profile}).profile == profile);
    assert(parse({"help"}).profile.empty() && parse({"list"}).profile.empty());
    reject({"_start", "--root", root.string(), "--exclusive", "--ownership-id",
            std::string(32, 'a')},
           "PROFILE_NAME:");
    reject({"_supervise", "--root", root.string()}, "PROFILE_NAME:");
    const auto providers =
            parse({"start", machine.string(), "--provider", (root / "provider-a.json").string(),
                   "--provider", (root / "provider-b.json").string()});
    assert(providers.providers.size() == 2);
    reject({"start", machine.string(), "--cluster=off", "--seconds", "2"}, "CLI_ARGUMENT:");
    reject({"patch", machine.string(), "--values", "[]"}, "CLI_ARGUMENT:");
    reject({"patch", machine.string(), "--values", "{"}, "CLI_ARGUMENT:");
    reject({"build-finalize", "passion-11-russian-20260403-2.1.4.80"}, "CLI_COMMAND:");

    for (const auto *option : {"--android-only", "--candidate", "--candidate-sha256"}) {
        reject({"build", "passion-11-russian-20260403-2.1.4.80", option}, "CLI_ARGUMENT:");
    }

    const auto full_build =
            parse({"build", "free-11-chinese-20260731-7.3.1", "--source=update.zip"});
    assert(full_build.cluster && full_build.multimedia);
    const auto android_build = parse({"build", "free-11-chinese-20260731-7.3.1", "--cluster=off",
                                      "--multimedia=on", "--source=update.zip"});
    assert(!android_build.cluster && android_build.multimedia);
    const auto qnx_build = parse({"build", "passion-11-russian-20260403-2.1.4.80",
                                  "--multimedia=off", "--source=update.zip"});
    assert(qnx_build.cluster && !qnx_build.multimedia);
    reject({"build", profile, "--cluster=off", "--multimedia=off"}, "CLI_ARGUMENT:");
    reject({"build", profile, "--background"}, "CLI_ARGUMENT:");
    reject({"build", profile, "--seconds", "1"}, "CLI_ARGUMENT:");
    const auto accepted = root / ".local/work/accepted/acceptance.json";
    const std::string accepted_pin(64, 'a');
    const auto reuse =
            parse({"build", "free-11-chinese-20260731-7.3.1", "--reuse-qnx", accepted.string(),
                   "--reuse-qnx-sha256", accepted_pin, "--source=update.zip"});
    assert(reuse.reuse_qnx == accepted && reuse.reuse_qnx_sha256 == accepted_pin && reuse.cluster &&
           reuse.multimedia);
    reject({"build", profile, "--reuse-qnx", accepted.string()}, "CLI_ARGUMENT:");
    reject({"build", profile, "--reuse-qnx-sha256", accepted_pin}, "CLI_ARGUMENT:");
    reject({"build", profile, "--cluster=off", "--reuse-qnx", accepted.string(),
            "--reuse-qnx-sha256", accepted_pin},
           "CLI_ARGUMENT:");
    reject({"build", profile, "--reuse-qnx", accepted.string(), "--reuse-qnx-sha256", "wrong"},
           "CLI_ARGUMENT:");
    const auto source_reuse =
            parse({"build", "free-11-chinese-20260731-7.3.1", "--reuse-qnx", accepted.string(),
                   "--reuse-qnx-sha256", accepted_pin, "--reuse-qnx-source", machine.string(),
                   "--source=update.zip"});
    assert(source_reuse.reuse_qnx_source == machine);
    reject({"build", profile, "--reuse-qnx-source", machine.string()}, "CLI_ARGUMENT:");
    const auto private_start =
            parse({"_start", "--root", root.string(), "--profile", profile, "--machine", "variant",
                   "--exclusive", "--ownership-id", std::string(32, 'a'), "--with-cluster"});
    assert(private_start.private_start && private_start.machine.name == "variant" &&
           private_start.machine.selected && private_start.cluster);
    // The default machine and the machine named like the profile reach one canonical name at the
    // CLI boundary; only the selection differs.
    auto private_machine = [&](std::vector<std::string> extra) {
        std::vector<std::string> words{
                "_start", "--root",      root.string(),    "--profile",
                profile,  "--exclusive", "--ownership-id", std::string(32, 'a')};
        words.insert(words.end(), extra.begin(), extra.end());

        return parse(words).machine;
    };
    const auto unnamed = private_machine({}), named = private_machine({"--machine", profile});
    assert(unnamed.name == profile && !unnamed.selected && unnamed.selector().empty());
    assert(named.name == unnamed.name && named.selected && named.selector() == profile);
    assert(parse({"status", machine.string()}).machine.name == named.name);
    reject({"start", machine.string(), "--exclusive"}, "CLI_ARGUMENT:");
    reject({"strat"}, "CLI_COMMAND:");
    assert(parse({"--version"}).command == "--version");
    reject({"patch", machine.string()}, "CLI_ARGUMENT:");
    const auto help = cli_help();
    assert(help.find("--version") != std::string_view::npos);
    assert(help.find("start MACHINE_PATH") != std::string_view::npos &&
           help.find("--cluster=on|off") != std::string_view::npos &&
           help.find("--multimedia=on|off") != std::string_view::npos &&
           help.find("--network=yes|no") != std::string_view::npos &&
           help.find("--microphone=yes|no") != std::string_view::npos);
    std::filesystem::remove_all(root);
    std::cout
            << "Public machine paths, preparation profiles, role flags and private bridge passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

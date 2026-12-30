#include "build_cli_test_host.hpp"
#include "deps.hpp"
#include "model.hpp"
#include "os/digest.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <string_view>
#include <thread>
using namespace voyemu;

static void require(bool value, const std::string &message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// The leading bytes of an executable in this host's format.
static std::string native_magic() {
    if (os::executable_format == "PE") {
        return "MZ";
    }

    return os::executable_format == "Mach-O" ? std::string("\xcf\xfa\xed\xfe", 4)
                                             : std::string("\177ELF", 4);
}

// A fake adb that answers `devices` from the state beside its working directory and connects a
// listed network address. The test binary plays the adb of the installed SDK fixture, so the
// counter of its calls proves that a rejected command starts no adb at all.
static int fake_adb(int argc, char **argv) {
    const std::string_view command = argv[1];

    std::ofstream("adb-calls", std::ios::app) << command << '\n';

    if (command == "connect") {
        if (argc < 3) {
            return 1;
        }

        const std::string_view address = argv[2];
        std::ifstream state("adb-devices.state");
        std::string line, listed;

        while (std::getline(state, line)) {
            if (line == "fail") {
                std::cout << "cannot connect\n";

                return 1;
            }

            listed += line + '\n';
        }

        if (listed.find(std::string(address) + "\tdevice") == std::string::npos) {
            if (address != "10.0.0.5:5555") {
                std::cout << "failed to connect to " << address << '\n';

                return 1;
            }

            std::ofstream("adb-devices.state", std::ios::app) << address << "\tdevice\n";
        }

        std::cout << "connected to " << address << '\n';

        return 0;
    }

    std::ifstream state("adb-devices.state");
    std::string line, listed;

    while (std::getline(state, line)) {
        if (line == "fail") {
            std::cout << "adb failed\n";

            return 1;
        }

        listed += line + '\n';
    }

    std::cout << listed;

    return 0;
}

// Writes an installed SDK whose adb is this test binary; the receipt is the one deps verifies.
static void write_fake_sdk(const std::filesystem::path &root, const std::filesystem::path &self) {
    const auto sdk = root / ".local/toolchains/native-sdk";

    ensure_private_directory(sdk);
    const auto put = [](const std::filesystem::path &file, const std::string &text) {
        ensure_private_directory(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    const auto suffix = std::string(os::executable_suffix);
    Json receipt = {
            {"schema", 1}, {"host", native_dependency_host()}, {"components", Json::array()}};

    for (const auto &component : native_dependencies(native_dependency_host())) {
        put(sdk / component.target / "source.properties",
            "Pkg.Revision=" + component.revision + "\n");

        for (const auto &executable : component.executables) {
            const auto file = sdk / component.target / executable;

            if (component.target == "platform-tools" && executable == "adb" + suffix) {
                ensure_private_directory(file.parent_path());
                std::filesystem::copy_file(self, file);
            } else {
                put(file, native_magic() + "fake-sdk-fixture");

                if (!os::host_windows) {
                    std::filesystem::permissions(file, std::filesystem::perms::owner_all);
                }
            }
        }

        receipt["components"].push_back({{"target", component.target},
                                         {"revision", component.revision},
                                         {"archive_sha256", component.pin.sha256}});
    }

    Json files = Json::array();

    for (const auto &entry : std::filesystem::recursive_directory_iterator(sdk)) {
        if (entry.is_regular_file()) {
            files.push_back({{"path", entry.path().lexically_relative(sdk).generic_string()},
                             {"bytes", entry.file_size()},
                             {"sha256", sha256_file(entry.path())}});
        }
    }

    std::sort(files.begin(), files.end(), [](const Json &left, const Json &right) {
        return left.at("path").get<std::string>() < right.at("path").get<std::string>();
    });
    receipt["files"] = files.size();
    receipt["tree_sha256"] = sha256_bytes(files.dump());
    write_private_json(sdk / "native-deps.json", receipt);
}

// Resets the fake adb state and call counter beside the working directory root.
static void write_fake_adb(const std::filesystem::path &root, const std::string &serials) {
    std::ofstream(root / "adb-devices.state") << "List of devices attached\n" << serials;
    std::ofstream(root / "adb-calls");
}

static std::size_t fake_adb_calls(const std::filesystem::path &root) {
    std::ifstream calls(root / "adb-calls");

    require(calls.is_open(), "missing fake adb call counter");
    std::size_t count = 0;
    std::string line;

    while (std::getline(calls, line)) {
        count++;
    }

    require(calls.eof() && !calls.bad(), "unreadable fake adb call counter");

    return count;
}

// The Windows console writes CRLF line ends; the assertions read LF.
static auto execute_lf(const ProcessSpec &spec) {
    auto result = execute(spec, 15000);
    std::string output;

    for (std::size_t i = 0; i < result.output.size(); ++i) {
        if (result.output[i] != '\r' || i + 1 == result.output.size() ||
            result.output[i + 1] != '\n') {
            output += result.output[i];
        }
    }

    result.output = output;

    return result;
}

int main(int argc, char **argv) {
    // Reused as the adb of the installed SDK fixture, this binary answers its calls and counts
    // them beside the working directory.
    if (argc > 1 &&
        (std::string_view(argv[1]) == "devices" || std::string_view(argv[1]) == "connect")) {
        return fake_adb(argc, argv);
    }

    try {
        require(argc == 2, "CLI binary required");
        const auto self = std::filesystem::canonical(argv[0]);
        const auto project = std::filesystem::canonical(std::filesystem::path(__FILE__))
                                     .parent_path()
                                     .parent_path()
                                     .parent_path()
                                     .parent_path();
        // The log path deliberately contains "adb" even when no tool was launched.
        const auto root = std::filesystem::temp_directory_path() /
                          ("public-adb-build-" + random_token());
        ensure_private_directory(root / ".local/machines");
        struct Cleanup {
            std::filesystem::path root;

            ~Cleanup() {
                std::filesystem::remove_all(root);
            }
        } cleanup{root};
        const auto installed = root / ("voyemu" + std::string(voyemu::os::executable_suffix));
        std::filesystem::copy_file(std::filesystem::canonical(argv[1]), installed);
        write_fake_sdk(root, self);
        // A failed command names its JSON Lines log file in the installation.
        const auto named_log = [&](const std::string &output) {
            std::smatch match;
            require(std::regex_search(output, match, std::regex(R"(Log: ([^\n]+?\.log))")),
                    "failed command named no log: " + output);
            const std::filesystem::path log = match[1].str();
            require(log.parent_path() == root / ".local/work/logs" &&
                            std::filesystem::is_regular_file(log),
                    "named log is not a file of .local/work/logs: " + log.string());
            std::ifstream stream(log);

            return std::string(std::istreambuf_iterator<char>(stream), {});
        };
        // Log records look like "component: message"; the console of a command shows none.
        const auto shows_records = [](const std::string &output) {
            return std::regex_search(output, std::regex(R"((^|\n)[a-z][a-z_]*: )"));
        };

        const auto run_unknown = [&](const char *command) {
            ProcessSpec spec;
            spec.executable = installed;
            spec.arguments = {command, "nosuch", "--offline", "--lang=en"};
            spec.directory = root;

            return execute(spec, 15000);
        };

        // An unknown profile stops deps and build before any work.
        for (const auto *command : {"deps", "build", "export"}) {
            ProcessSpec spec;
            spec.executable = installed;
            spec.directory = root;
            spec.arguments = {command, "nosuch", "--lang=en"};

            if (std::string(command) != "deps") {
                spec.arguments.emplace_back("--source=adb");
            }

            if (std::string(command) == "export") {
                spec.arguments.emplace_back("--output=" + root.string());
            }

            spec.arguments.emplace_back("--offline");

            const auto unknown = execute_lf(spec);
            require(!unknown.timed_out && unknown.exit_code == 4 &&
                            unknown.output.starts_with("Voyemu: PROFILE_NOT_FOUND:"),
                    std::string(command) + " accepted an unknown profile: " + unknown.output);
        }

        // The removed fetch reports its replacement and imports nothing, whatever its
        // arguments are.
        for (const auto &arguments : std::vector<std::vector<std::string>>{
                     {"fetch"},
                     {"fetch", "nosuch", "--source=adb"},
                     {"fetch", "--help"},
                     {"fetch", "free-11-chinese-20260731-7.3.1", "--source=/absent/archive.zip"}}) {
            ProcessSpec spec;
            spec.executable = installed;
            spec.arguments = arguments;
            spec.arguments.emplace_back("--lang=en");
            spec.directory = root;
            spec.output = root / "fetch-removed.log";
            const auto removed = execute_lf(spec);
            require(!removed.timed_out && removed.exit_code == 4 &&
                            removed.output.starts_with("Voyemu: FETCH_REMOVED: ") &&
                            removed.output.find("voyemu build") != std::string::npos,
                    "the removed fetch did not report its replacement: " + removed.output);

            for (const auto &entry :
                 std::filesystem::directory_iterator(root / ".local/profiles")) {
                require(entry.path().filename().string() != "nosuch",
                        "the removed fetch imported a profile");
            }
        }

        // Ctrl+C reaches the child as SIGINT on POSIX hosts.
        if (!voyemu::os::host_windows) {
            // Ctrl+C stops export while it hashes the update archive and ends it with code 130.
            {
                // A synthetic profile whose owner archive the import hashes for seconds.
                const std::string synthetic = "sigint-fixture";
                const auto archive = root / "update.zip";
                const std::string pin(64, '0');
                write_private_json(root / "profiles" / synthetic / "profile.json",
                                   {{"schema", 1},
                                    {"acquisition",
                                     {{"format", "pinned-zip-tgz-raw-scatter"},
                                      {"diff", false},
                                      {"qnxOriginals", Json::array({"role.img"})}}},
                                    {"ownerUpdate",
                                     {{"file", "update.zip"},
                                      {"bytes", 4ULL << 30},
                                      {"sha256", pin},
                                      {"inner", {{"file", "inner.tgz"}, {"sha256", pin}}}}}});
                write_private_json(
                        root / "profiles" / synthetic / "profile-qnx.json",
                        {{"schema", 1},
                         {"originals", {{"role.img", {{"file", "role.img"}, {"sha256", pin}}}}},
                         {"update",
                          {{"container", "zip-stored-tgz"},
                           {"sha256", pin},
                           {"nested_member", "inner.tgz"},
                           {"nested_sha256", pin}}}});
                std::ofstream(archive).close();
                std::filesystem::resize_file(archive, 4ULL << 30);
                ProcessSpec spec;
                spec.executable = installed;
                spec.arguments = {"export", synthetic, "--source=" + archive.string(),
                                  "--output=" + root.string(), "--lang=en"};
                spec.directory = root;
                spec.output = root / "export-interrupted.log";
                auto exported = ChildProcess::launch(spec);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                const auto signalled = std::chrono::steady_clock::now();
                require(interrupt_child(exported.pid()), "SIGINT not sent");

                while (exported.alive() &&
                       std::chrono::steady_clock::now() - signalled < std::chrono::seconds(30)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }

                const auto stopped = std::chrono::steady_clock::now() - signalled;
                std::ifstream log(spec.output);
                const std::string output(std::istreambuf_iterator<char>(log), {});
                require(!exported.alive() && exported.exit_code() == 130 &&
                                stopped < std::chrono::seconds(3) &&
                                output.find(
                                        "Voyemu: INTERRUPTED: the command was interrupted.\nLog: ") !=
                                        std::string::npos,
                        "Ctrl+C did not stop export promptly with code 130: " +
                                std::to_string(exported.exit_code()) + " " + output);
                require(named_log(output).find("\"command.started\"") != std::string::npos,
                        "interrupted export log lacks its start record");
                std::filesystem::remove(archive);
            }
        }

        // build reads its OEM inputs only from an explicit --source; wrong sources stop before
        // any preparation, without touching adb.
        {
            const auto *profile = "free-11-chinese-20260731-7.3.1";
            const auto file = root / "profiles" / profile / "profile.json";
            const auto definition =
                    read_private_json(project / "profiles" / profile / "profile.json");
            require(definition.at("status") == "ready", "API30 source acceptance scope differs");
            write_private_json(file, definition);
            const auto base = std::filesystem::path("profiles/common/android-bases") /
                              (definition.at("targets").at("x86").value(
                                       "androidBase", std::string("api31-layout")) +
                               ".json");
            ensure_private_directory((root / base).parent_path());
            std::filesystem::copy_file(project / base, root / base,
                                       std::filesystem::copy_options::skip_existing);
            const auto pin = sha256_file(file);
            auto run = [&](std::vector<std::string> arguments) {
                ProcessSpec command;
                command.executable = installed;
                command.arguments = std::move(arguments);
                command.arguments.emplace_back("--lang=en");
                command.directory = root;

                return execute_lf(command);
            };

            // A fake adb of an installed SDK counts every call; these preflight paths start none.
            write_fake_adb(root, "vehicle-001\tdevice\n");
            // A missing --source fails before any preparation, without a log of started work.
            const auto missing = run({"build", profile, "--offline"});
            require(!missing.timed_out && missing.exit_code == 4 &&
                            missing.output.find("CLI_ARGUMENT:") != std::string::npos &&
                            missing.output.find("--source") != std::string::npos &&
                            missing.output.find("Selected") == std::string::npos,
                    "build without --source did not stop before preparation: " + missing.output);

            // A wrong local path stays a local error: nothing connects to adb.
            const auto absent =
                    run({"build", profile, "--offline",
                         "--source=" + (root / "absent-kit").make_preferred().string()});
            const auto rejected_locally = [&](const auto &result) {
                return !result.timed_out && result.exit_code == 4 &&
                       result.output.find("SOURCE_PATH:") != std::string::npos &&
                       result.output.find("Selected") == std::string::npos &&
                       fake_adb_calls(root) == 0;
            };
            require(rejected_locally(absent), "absent kit did not fail locally: " + absent.output);

            for (const auto &path :
                 {(root / "dir" / "absent").make_preferred().string(),
                  (std::filesystem::path(".") / "absent-kit").string(),
                  (std::filesystem::path("dir") / "absent").string(), std::string("dir/absent")}) {
                for (const auto *op : {"build", "export"}) {
                    std::vector<std::string> args{op, profile, "--offline", "--source=" + path};

                    if (std::string_view(op) == "export") {
                        args.emplace_back("--output=" + (root / "absent-output").string());
                    }

                    const auto result = run(std::move(args));
                    require(rejected_locally(result),
                            std::string(op) +
                                    " did not reject missing path locally: " + result.output);
                }
            }

            // A directory that is not a kit fails the same way.
            ensure_private_directory(root / "plain-directory");
            const auto plain = run({"build", profile, "--offline",
                                    "--source=" + (root / "plain-directory").string()});
            require(plain.output.find("SOURCE_KIT:") != std::string::npos,
                    "an existing directory without a kit did not fail as SOURCE_KIT: " +
                            plain.output);
            require(!plain.timed_out && plain.exit_code == 4 &&
                            plain.output.find("SOURCE_KIT:") != std::string::npos,
                    "ordinary directory was accepted as a kit: " + plain.output);

            // The bare archive name and the obvious help paths stay local sources when they are
            // absent: they are not serials, and nothing runs adb.
            const auto absent_archive = run({"build", profile, "--offline", "--source=update.zip"});
            require(!absent_archive.timed_out && absent_archive.exit_code == 4 &&
                            absent_archive.output.find("SOURCE_PATH:") != std::string::npos &&
                            fake_adb_calls(root) == 0,
                    "the absent bare archive of the help did not stay a local source: " +
                            absent_archive.output);
            const auto absent_help = run({"build", profile, "--offline",
                                          "--source=fetch-library/" + std::string(profile)});
            require(!absent_help.timed_out && absent_help.exit_code == 4 &&
                            absent_help.output.find("SOURCE_PATH:") != std::string::npos &&
                            fake_adb_calls(root) == 0,
                    "the absent help library path did not stay a local source: " +
                            absent_help.output);
            const auto absent_help_archive =
                    run({"build", profile, "--cluster=off", "--offline", "--source=update.zip"});
            require(!absent_help_archive.timed_out && absent_help_archive.exit_code == 4 &&
                            absent_help_archive.output.find("SOURCE_PATH:") != std::string::npos,
                    "the absent help archive path did not stay a local source: " +
                            absent_help_archive.output);

            // A busy export output stops before the vehicle tools of a device source, also
            // online; offline mode stops the vehicle before its tools too.
            ensure_private_directory((root / "export-busy") / profile);
            const auto busy_export = run({"export", profile, "--source=adb",
                                          "--output=" + (root / "export-busy").string()});
            require(!busy_export.timed_out && busy_export.exit_code == 4 &&
                            busy_export.output.find("EXPORT_OUTPUT") != std::string::npos &&
                            fake_adb_calls(root) == 0,
                    "a busy export output did not stop before the vehicle tools: " +
                            busy_export.output);
            const auto busy_export_offline = run({"export", profile, "--source=adb", "--offline",
                                                  "--output=" + (root / "export-busy").string()});
            require(!busy_export_offline.timed_out && busy_export_offline.exit_code == 4 &&
                            busy_export_offline.output.find("EXPORT_OUTPUT") != std::string::npos,
                    "an offline busy export output did not stop before the vehicle tools: " +
                            busy_export_offline.output);
            const auto offline_build = run({"build", profile, "--source=adb", "--offline"});
            require(!offline_build.timed_out && offline_build.exit_code == 4 &&
                            offline_build.output.find("FETCH_SERIAL") != std::string::npos &&
                            offline_build.output.find("online mode") != std::string::npos,
                    "offline build did not stop the vehicle source before its tools: " +
                            offline_build.output);
            // A valid serial and a network address remain device sources, and offline stops both
            // before any tool.
            const auto offline_serial =
                    run({"build", profile, "--source=vehicle-123", "--offline"});
            require(!offline_serial.timed_out && offline_serial.exit_code == 4 &&
                            offline_serial.output.find("FETCH_SERIAL") != std::string::npos &&
                            offline_serial.output.find("online mode") != std::string::npos,
                    "offline build did not stop a valid serial before its tools: " +
                            offline_serial.output);
            const auto offline_address =
                    run({"build", profile, "--source=10.0.0.5:5555", "--offline"});
            require(!offline_address.timed_out && offline_address.exit_code == 4 &&
                            offline_address.output.find("FETCH_SERIAL") != std::string::npos &&
                            offline_address.output.find("online mode") != std::string::npos,
                    "offline build did not stop a network address before its tools: " +
                            offline_address.output);
            const auto absent_output = run({"export", profile, "--source=bogus-vehicle",
                                            "--output=" + (root / "export-missing").string()});
            require(!absent_output.timed_out && absent_output.exit_code == 4 &&
                            absent_output.output.find("EXPORT_OUTPUT:") != std::string::npos &&
                            !std::filesystem::exists(root / "export-missing") &&
                            fake_adb_calls(root) == 0,
                    "missing export root did not stop before adb: " + absent_output.output);

            const auto machine = root / "machines" / profile;
            ensure_private_directory(machine);
            const auto conflict = run({"build", profile, "--source=bogus-vehicle"});
            require(!conflict.timed_out && conflict.exit_code == 4 &&
                            conflict.output.find("PROFILE_BUILD:") != std::string::npos &&
                            conflict.output.find("already exists") != std::string::npos &&
                            fake_adb_calls(root) == 0 && std::filesystem::is_empty(machine),
                    "default machine conflict did not stop before adb: " + conflict.output);
            std::filesystem::remove(machine);

            for (const auto *name : {"otaPack.tgz", "otaPack.TGZ"}) {
                const auto tgz = run({"build", profile, std::string("--source=") + name});
                require(!tgz.timed_out && tgz.exit_code == 4 &&
                                tgz.output.find("SOURCE_PATH:") != std::string::npos &&
                                fake_adb_calls(root) == 0,
                        "missing tgz reached adb: " + tgz.output);
            }

            ensure_private_directory(root / "export-offline");
            const auto offline_vehicle =
                    run({"export", profile, "--source=bogus-vehicle", "--offline",
                         "--output=" + (root / "export-offline").string()});
            require(!offline_vehicle.timed_out && offline_vehicle.exit_code == 4 &&
                            offline_vehicle.output.find("FETCH_SERIAL") != std::string::npos &&
                            offline_vehicle.output.find("online mode") != std::string::npos,
                    "offline mode did not stop the vehicle source before its tools: " +
                            offline_vehicle.output);
            require(fake_adb_calls(root) == 0, "rejected source paths made " +
                                                       std::to_string(fake_adb_calls(root)) +
                                                       " adb calls");

            // The positive control proves the same installed fake adb is used once an online
            // vehicle source actually resolves a device.
            write_fake_adb(root, "vehicle-001\tdevice\n");
            ensure_private_directory(root / "export-positive");
            const auto resolved = run({"export", profile, "--source=bogus-vehicle",
                                       "--output=" + (root / "export-positive").string()});
            require(!resolved.timed_out && resolved.exit_code == 4 &&
                            resolved.output.find("SOURCE_ADB") != std::string::npos &&
                            resolved.output.find("vehicle-001") != std::string::npos &&
                            resolved.output.find("FETCH_SERIAL") == std::string::npos,
                    "the installed fake adb did not resolve an online vehicle source: " +
                            resolved.output);
            require(fake_adb_calls(root) == 1, "the resolved vehicle made " +
                                                       std::to_string(fake_adb_calls(root)) +
                                                       " adb calls instead of one devices read");
            // Negative control: the same SOURCE_PATH output cannot mask a real call.
            require(!rejected_locally(absent), "local rejection check missed an adb invocation");

            require(sha256_file(file) == pin &&
                            !std::filesystem::exists(root / "machines" / profile) &&
                            std::filesystem::is_empty(root / ".local/machines"),
                    "rejected builds changed status, published a machine or started a session");
        }

        // A kit source reads exactly the pinned bytes of its originals: before Java and any
        // tool dependency the build verifies the owner plan of the profile in place, without a
        // copy, a record in the kit or a machine.
        {
            write_fake_adb(root, "vehicle-001\tdevice\n");
            const std::string profile = "kit-fixture";
            const auto own = std::string("owner.jar");
            const std::string bytes = "owner";
            const auto definition =
                    Json{{"schema", 1},
                         {"android",
                          {{"package", "system-images;android-30;default;" +
                                               std::string(os::host_android_abi)}}},
                         {"original",
                          {{own,
                            {{"file", own},
                             {"bytes", bytes.size()},
                             {"sha256", sha256_bytes(bytes)},
                             {"acquisition", {{"image", "system"}, {"path", "/system/own"}}}}}}}};
            write_private_json(root / "profiles" / profile / "profile.json", definition);

            // The kit is the exact portable kit that export writes for these originals.
            const auto kit = root / "kit-library" / profile;
            const auto originals = kit / "payload" / "originals";
            ensure_private_directory(originals);
            {
                std::ofstream output(originals / own, std::ios::binary | std::ios::trunc);
                output << bytes;
            }
            write_private_json(kit / "fetch.json",
                               {{"schema", 1},
                                {"profile", profile},
                                {"format", "voyemu-prepared-profile"},
                                {"files", Json::array({{{"path", "originals/" + own},
                                                        {"sha256", sha256_bytes(bytes)},
                                                        {"bytes", bytes.size()},
                                                        {"role", "android-original"}}})}});

            // The inventory of the kit proves no command wrote anything into it.
            const auto kit_inventory = [&] {
                std::map<std::string, std::string> files;
                std::vector<std::string> links;

                for (const auto &entry : std::filesystem::recursive_directory_iterator(kit)) {
                    if (entry.is_symlink()) {
                        links.push_back(entry.path().lexically_relative(kit).generic_string());
                        continue;
                    }

                    if (entry.is_regular_file()) {
                        files[entry.path().lexically_relative(kit).generic_string()] =
                                sha256_file(entry.path());
                    }
                }

                return std::pair{files, links};
            };
            const auto planted = kit_inventory();
            const auto build = [&](const std::string &source) {
                ProcessSpec command;
                command.executable = installed;
                command.arguments = {"build",     profile,     "--cluster=off",
                                     "--offline", "--lang=en", "--source=" + source};
                command.directory = root;

                return execute_lf(command);
            };

            // Both path forms of the same kit read the same originals: the kit directory itself
            // and the library root that holds it. A valid kit passes its verification and stops
            // at the offline dependency boundary of the missing helper assets.
            const auto valid = build(kit.string());
            require(!valid.timed_out && valid.exit_code == 4 &&
                            valid.output.find("Voyemu: DOWNLOAD_OFFLINE:") != std::string::npos &&
                            valid.output.find("FETCH_SHA") == std::string::npos,
                    "a valid kit did not stop at the missing offline helper tools: " +
                            valid.output);
            const auto valid_library = build((root / "kit-library").string());
            require(valid_library.exit_code == 4 &&
                            valid_library.output.find("Voyemu: DOWNLOAD_OFFLINE:") !=
                                    std::string::npos,
                    "the library path form of the kit did not stop at its offline boundary: " +
                            valid_library.output);

            // One byte of the same size fails the exact pins of the profile, before Java and
            // any tool; nothing is copied into the installation and nothing is written back.
            const auto original_file = originals / own;
            {
                std::ofstream output(original_file, std::ios::binary | std::ios::trunc);
                output << "Xwner";
            }
            const auto tampered = build(kit.string());
            require(tampered.exit_code == 4 &&
                            tampered.output.find("Voyemu: FETCH_SHA:") != std::string::npos,
                    "one substituted byte of the kit did not fail as FETCH_SHA: " +
                            tampered.output);
            {
                std::ofstream output(original_file, std::ios::binary | std::ios::trunc);
                output << bytes;
            }

            // A changed manifest pin fails as the manifest of the profile, before its bytes.
            {
                auto manifest = read_private_json(kit / "fetch.json");
                manifest["files"][0]["sha256"] = sha256_bytes("other");
                write_private_json(kit / "fetch.json", manifest);
            }
            const auto repinned = build(kit.string());
            require(repinned.exit_code == 4 &&
                            repinned.output.find("Voyemu: PROFILE_ORIGINALS_MANIFEST:") !=
                                    std::string::npos &&
                            repinned.output.find("FETCH_SHA") == std::string::npos,
                    "a changed manifest pin did not fail as PROFILE_ORIGINALS_MANIFEST: " +
                            repinned.output);
            {
                auto manifest = read_private_json(kit / "fetch.json");
                manifest["files"][0]["sha256"] = sha256_bytes(bytes);
                write_private_json(kit / "fetch.json", manifest);
            }

            // A linked original is rejected as a link, with the kit intact.
            std::filesystem::remove(original_file);
            std::filesystem::create_directory_symlink(root / "profiles", original_file);
            const auto linked = build(kit.string());
            require(linked.exit_code == 4 &&
                            linked.output.find("Voyemu: PROFILE_ORIGINALS_LINK:") !=
                                    std::string::npos,
                    "a linked kit original was not rejected as a link: " + linked.output);
            std::filesystem::remove(original_file);
            {
                std::ofstream output(original_file, std::ios::binary | std::ios::trunc);
                output << bytes;
            }

            const auto after = kit_inventory();
            require(after.first == planted.first &&
                            std::filesystem::is_empty(root / ".local/machines") &&
                            !std::filesystem::exists(root / "machines" / profile) &&
                            !std::filesystem::exists(root / ".local/profiles" / profile),
                    "a kit build copied originals, published a machine or recorded into the root");
            require(fake_adb_calls(root) == 0, "a kit source made " +
                                                       std::to_string(fake_adb_calls(root)) +
                                                       " adb calls instead of none");
        }

        // Copy the actual target definitions and preparation recipes; the installed SDK fixture
        // keeps its fake adb, while the helper caches stay empty.
        {
            const std::string profile = "passion-11-russian-20260403-2.1.4.80";
            const auto source = project / "profiles" / profile;
            const auto expected = root / "profiles" / profile;
            constexpr std::size_t profile_limit = 1 << 20;
            const auto definition = read_private_json(source / "profile.json", profile_limit);
            write_private_json(expected / "profile.json", definition, profile_limit);

            for (const auto &[name, entry] : definition.at("targets").items()) {
                if (entry.contains("androidBase")) {
                    const auto base = std::filesystem::path("profiles/common/android-bases") /
                                      (entry.at("androidBase").get<std::string>() + ".json");
                    ensure_private_directory((root / base).parent_path());
                    std::filesystem::copy_file(project / base, root / base,
                                               std::filesystem::copy_options::skip_existing);
                }
            }

            ProcessSpec spec;
            spec.executable = installed;
            spec.directory = root;
            // Each declared target, and the default one of the host ABI, either reaches its
            // preparation or names the missing host capability before preparing anything.
            const auto attempt = [&](const std::string &name, bool explicit_target) {
                const auto &entry = definition.at("targets").at(name);
                const auto abi = entry.at("guestAbi").get<std::string>();
                const bool translated = abi != os::host_android_abi;
                const auto machine = std::filesystem::path("machines") /
                                     (translated ? profile + "-" + name : profile);
                spec.arguments = {"build", profile, "--offline", "--lang=en",
                                  "--source=" + (root / "absent-kit").string()};

                if (explicit_target) {
                    spec.arguments.emplace_back("--target=" + name);
                }

                const auto result = execute_lf(spec);
                require(!result.timed_out && result.exit_code == 4 &&
                                (result.output.find("software translation") != std::string::npos) ==
                                        translated,
                        "targeted build did not stop at its fixture boundary or warn about "
                        "translation: " +
                                result.output);

                const auto kernel = definition.at("android").value("development_kernel", Json{});
                const bool kernel_missing = !entry.contains("developmentKernel") &&
                                            kernel.is_object() && kernel.at("abi") != abi;

                if (kernel_missing) {
                    require(result.output.find("Voyemu: PROFILE_TARGET:") != std::string::npos,
                            "a target without the kernel of its ABI did not name it: " +
                                    result.output);
                } else {
                    // The source stops the build before any preparation; the selected machine
                    // name still shows in the target report of the header.
                    require(result.output.find("Voyemu: SOURCE_PATH:") != std::string::npos,
                            "targeted build did not stop at the missing kit source: " +
                                    result.output);
                }

                require(!std::filesystem::exists(root / machine) &&
                                std::filesystem::is_empty(root / ".local/machines"),
                        "offline targeted build published a machine or started a session");
            };

            for (const auto &[name, entry] : definition.at("targets").items()) {
                attempt(name, true);

                if (entry.at("guestAbi").get<std::string>() == os::host_android_abi) {
                    attempt(name, false);
                }
            }
        }

        // build refuses an existing machine before any work and names the next steps; --force
        // needs an existing machine.
        {
            const std::string profile = "free-11-chinese-20260731-7.3.1";
            ensure_private_directory(root / "machines" / profile);
            ProcessSpec spec;
            spec.executable = installed;
            // The machine exists; with a wrong kit source build still reports the machine only
            // with a valid source, so the fixture checks the earlier stages here and the machine
            // conflict stays covered by the unit tests of profile_build.
            spec.arguments = {"build", profile, "--offline", "--lang=en",
                              "--source=" + (root / "absent-kit").string()};
            spec.directory = root;
            const auto existing = execute_lf(spec);
            require(!existing.timed_out && existing.exit_code == 4 &&
                            existing.output.find("SOURCE_PATH:") != std::string::npos,
                    "build with a wrong kit source did not stop before the machine: " +
                            existing.output);
            std::filesystem::remove(root / "machines" / profile);
            spec.arguments = {"build",     profile,
                              "--force",   "--offline",
                              "--lang=en", "--source=" + (root / "absent-kit").string()};
            const auto missing = execute(spec, 15000);
            require(!missing.timed_out && missing.exit_code == 4 &&
                            missing.output.find("SOURCE_PATH:") != std::string::npos,
                    "build --force with a wrong kit source did not stop early: " + missing.output);
        }

        // The read-only list keeps no log.
        {
            ProcessSpec spec;
            spec.executable = installed;
            spec.arguments = {"list", "--lang=en"};
            spec.directory = root;
            const auto listed = execute(spec, 15000);
            bool logged = false;

            for (const auto &entry :
                 std::filesystem::directory_iterator(root / ".local/work/logs")) {
                logged |= entry.path().filename().string().starts_with("list-");
            }

            require(!listed.timed_out && listed.exit_code == 0 && !logged &&
                            !shows_records(listed.output),
                    "list wrote a log or printed records: " + listed.output);
        }

        // JSON automation keeps its single JSON reply and writes no command log.
        {
            ProcessSpec spec;
            spec.executable = installed;
            spec.arguments = {"test", "--request", (root / "missing-request.json").string()};
            spec.directory = root;
            const auto reply = execute(spec, 15000);
            const auto parsed = Json::parse(reply.output, nullptr, false);
            require(!reply.timed_out && reply.exit_code == 4 && parsed.is_object() &&
                            parsed.at("ok") == false,
                    "test did not keep its JSON reply");

            // A missing request value fails during parsing, before test_command runs.
            for (const auto &arguments : std::vector<std::vector<std::string>>{
                         {"test", "--lang=ru", "--request"},
                         {"--lang=ru", "test", "--request"},
                         {"--lang=ru", "--lang=en", "test", "--request"}}) {
                spec.arguments = arguments;
                const auto failed = execute_lf(spec);
                const auto response = Json::parse(failed.output, nullptr, false);
                require(!failed.timed_out && failed.exit_code == 4 && response.is_object() &&
                                response.at("schema") == 1 && response.at("request_id").is_null() &&
                                response.at("ok") == false &&
                                response.at("error").at("code") == "CLI_ARGUMENT" &&
                                response.at("error").at("retryable") == false &&
                                response.at("error").at("outcome") == "not_started" &&
                                failed.output == response.dump() + '\n',
                        "test argument failure did not return a single JSON error");
            }

            // Neither an operand nor an option value selects JSON automation.
            for (const auto &arguments : std::vector<std::vector<std::string>>{
                         {"--lang=ru", "list", "test"},
                         {"list", "--request", "test", "--lang=ru"}}) {
                spec.arguments = arguments;
                const auto failed = execute_lf(spec);
                require(!failed.timed_out && failed.exit_code == 4 &&
                                failed.output.starts_with("Voyemu: CLI_ARGUMENT:"),
                        "a test operand changed the CLI error format");
            }

            for (const auto &entry :
                 std::filesystem::directory_iterator(root / ".local/work/logs")) {
                require(!entry.path().filename().string().starts_with("test-"),
                        "test wrote a command log");
            }
        }

        // The preparation commands recreate the missing roots of .local as private directories.
        for (const auto *name : {"profiles", "toolchains", "work", "machines"}) {
            const auto directory = root / ".local" / name;
            require(std::filesystem::is_directory(directory) &&
                            !std::filesystem::is_symlink(directory),
                    std::string("preparation did not recreate .local/") + name);

            // Windows guards the directories with ACLs, not mode bits.
            if (!voyemu::os::host_windows) {
                require(std::filesystem::status(directory).permissions() ==
                                std::filesystem::perms::owner_all,
                        std::string(".local/") + name + " is not private");
            }
        }

        std::cout
                << "Public Free/Passion API30 build roles reach genuine offline preparation without false readiness or guests\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

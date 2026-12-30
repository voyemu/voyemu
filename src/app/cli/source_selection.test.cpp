#include "source_selection.hpp"
#include "check.hpp"
#include "cli_messages.hpp"
#include "core/model.hpp"
#include "core/process.hpp"
#include "error.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace voyemu;
using voyemu::cli::SourceSelection;

static void require(bool value, const std::string &message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

static void rejected(std::string_view value, bool allow_kit, std::string_view code) {
    bool failed = false;

    try {
        (void)voyemu::cli::select_command_source(value, allow_kit);
    } catch (const std::exception &error) {
        failed = std::string(error.what()).starts_with(code);
    }

    if (!failed) {
        throw std::runtime_error("source was not rejected with " + std::string(code) + ": " +
                                 std::string(value));
    }
}

// A fake adb that answers `devices` from its per-call state file or connects a listed network
// address; the production path passes the platform-tools adb and runs the same code. The fake is
// this test binary run again in the work directory of the call, like the child of
// import_scope.test.cpp, so the suite runs on every host; it counts every call in adb-calls
// beside that state, and the zero of that counter proves a path calls no adb.
static int fake_adb(const char *const *arguments) {
    const std::string_view command = arguments[1];

    std::ofstream("adb-calls", std::ios::app) << command << '\n';

    if (command == "connect") {
        const std::string_view address = arguments[2];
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

// Prepares the shared state directory of the fake adb that this test binary plays once the
// production path runs it with `devices` or `connect` from that directory, and resets the call
// counter beside it.
static void write_fake_adb(const std::filesystem::path &work, const std::string &serials) {
    voyemu::ensure_private_directory(work);
    std::ofstream(work / "adb-devices.state") << "List of devices attached\n" << serials;
    std::ofstream(work / "adb-calls");
}

// The test binary itself: it answers the fake adb calls of the work directory, without a copy.
static std::filesystem::path fake_adb_tool() {
    return voyemu::os::executable_path();
}

// The number of adb calls of the fake so far.
static std::size_t fake_adb_calls(const std::filesystem::path &work) {
    std::ifstream calls(work / "adb-calls");
    std::size_t count = 0;
    std::string line;

    while (std::getline(calls, line)) {
        count++;
    }

    return count;
}

int main(int argc, char **argv) try {
    // Reused as the fake adb, this binary answers the devices and connect calls of the production
    // path from its work directory.
    if (argc > 1 &&
        (std::string_view(argv[1]) == "devices" || std::string_view(argv[1]) == "connect")) {
        return fake_adb(argv);
    }

    using voyemu::cli::select_command_source;
    const auto root = std::filesystem::absolute(".local/work/tmp") /
                      ("source-selection-" + voyemu::random_token());
    voyemu::ensure_private_directory(root);
    struct Cleanup {
        std::filesystem::path directory;

        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(directory, ignored);
        }
    } cleanup{root};

    // Local archives and kits resolve; wrong paths stay local errors that never touch adb.
    {
        std::ofstream(root / "update.zip") << "zip";
        const auto archive = select_command_source((root / "update.zip").string(), true);
        require(archive.kind == SourceSelection::Kind::UpdateArchive &&
                        archive.path == root / "update.zip",
                "a local archive file did not resolve as one");

        require(select_command_source("adb", false).kind == SourceSelection::Kind::Device,
                "adb did not select the device source");
        const auto network = select_command_source("10.0.0.5:5555", true);
        require(network.kind == SourceSelection::Kind::Device && network.device == "10.0.0.5:5555",
                "IP:PORT did not select the network device");
        rejected("10.0.0.5:99999", true, "SOURCE_ARGUMENT:");
        // A partial dotted word is a serial, not a broken address.
        const auto misdotted = select_command_source("10.0.0:5555", true);
        require(misdotted.kind == SourceSelection::Kind::Device &&
                        misdotted.device == "10.0.0:5555",
                "a partial dotted word did not resolve as a serial");

        // A bare word without a local file is a serial.
        const auto serial = select_command_source("vehicle-123", true);
        require(serial.kind == SourceSelection::Kind::Device && serial.device == "vehicle-123",
                "a bare word did not resolve as a serial");
        rejected("--bad", true, "SOURCE_");
        rejected("has space", true, "SOURCE_ARGUMENT:");

        // A wrong local path is a local error even for export, and never a device operation.
        for (const bool build : {true, false}) {
            rejected((root / "absent" / "update.zip").string(), build, "SOURCE_PATH:");
            rejected((root / "absent").make_preferred().string(), build, "SOURCE_PATH:");
            rejected("./absent-kit", build, "SOURCE_PATH:");
            const auto *expected = std::filesystem::path::preferred_separator == '\\'
                                           ? "SOURCE_PATH:"
                                           : "SOURCE_ARGUMENT:";
            rejected(R"(.\absent-kit)", build, expected);
            rejected(R"(dir\absent)", build, expected);
        }

        // The bare archive names of the help examples stay local sources when absent: they never
        // become serials that would reach adb.
        rejected("update.zip", false, "SOURCE_PATH:");
        rejected("UPDATE.ZIP", true, "SOURCE_PATH:");

        // An existing directory is a kit for build and never an export source.
        voyemu::ensure_private_directory(root / "kit");
        const auto kit = select_command_source((root / "kit").string(), true);
        require(kit.kind == SourceSelection::Kind::FetchKit && kit.path == root / "kit",
                "a directory did not resolve as a kit");
        rejected((root / "kit").string(), false, "EXPORT_SOURCE:");
    }

    // resolve_fetch_kit accepts the single kit and the library root, and nothing else.
    {
        const std::string profile = "fixture-profile";
        const auto library = root / "library";
        voyemu::ensure_private_directory(library / profile / "payload" / "originals");
        std::ofstream(library / profile / "fetch.json") << "{\"schema\":1}";

        const auto kit = voyemu::cli::resolve_fetch_kit(library, profile);
        require(kit == std::filesystem::weakly_canonical(library / profile / "payload" /
                                                         "originals"),
                "the library root did not resolve to the kit payload");

        const auto direct = voyemu::cli::resolve_fetch_kit(library / profile, profile);
        require(direct == kit, "the kit directory did not resolve to its payload");

        voyemu::ensure_private_directory(root / "other-library");
        bool failed = false;
        try {
            (void)voyemu::cli::resolve_fetch_kit(root / "other-library", profile);
        } catch (const voyemu::cli::LocalizedError &error) {
            failed = std::string(error.code()) == "SOURCE_KIT";
        }

        require(failed, "a directory without the kit did not fail");

        voyemu::ensure_private_directory(root / "payloadless" / "payload");
        std::ofstream(root / "payloadless" / "fetch.json") << "{\"schema\":1}";
        failed = false;
        try {
            (void)voyemu::cli::resolve_fetch_kit(root / "payloadless", profile);
        } catch (const voyemu::cli::LocalizedError &error) {
            failed = std::string(error.code()) == "SOURCE_KIT";
        }

        require(failed, "a kit without payload/originals did not fail");

        // A symlinked parent of the user path resolves to the same kit.
        std::filesystem::create_directory_symlink(library, root / "linked-library");
        const auto linked = voyemu::cli::resolve_fetch_kit(root / "linked-library", profile);
        require(linked == direct, "a symlinked library parent did not resolve in place");
    }

    // The device selector: one device resolves, none and several stop with a clear error, an
    // unknown serial names the connected devices, and a network address connects first.
    {
        const auto work = root / "adb";
        voyemu::ensure_private_directory(work);
        const auto adb = fake_adb_tool();
        write_fake_adb(work, "vehicle-001\tdevice\n");

        require(voyemu::cli::resolve_command_device(adb, work) == "vehicle-001",
                "adb did not resolve its single device");
        require(voyemu::cli::resolve_command_device(adb, work, "vehicle-001") == "vehicle-001",
                "adb did not accept the exact serial");
        require(voyemu::cli::resolve_command_device(adb, work, "10.0.0.5:5555") == "10.0.0.5:5555",
                "adb did not connect the network vehicle");
        // Every path that runs calls the tool: one devices read per resolution and one connect for
        // the address, the positive control of the counter.
        require(fake_adb_calls(work) == 4,
                "the resolved vehicles made " + std::to_string(fake_adb_calls(work)) +
                        " adb calls instead of one read and connect each");

        const auto expect = [&](const std::string &serials, const std::string &requested,
                                const std::string &within) {
            write_fake_adb(work, serials);
            bool failed = false;
            try {
                (void)voyemu::cli::resolve_command_device(adb, work, requested);
            } catch (const voyemu::cli::LocalizedError &error) {
                const auto code = std::string(error.code());
                failed = code == "SOURCE_ADB" &&
                         error.render(voyemu::cli::Language::english).find(within) !=
                                 std::string::npos;
            }

            if (!failed) {
                throw std::runtime_error("adb resolution was not rejected for: " + within);
            }
        };

        expect("", "", "no authorized vehicle");
        expect("vehicle-001\tdevice\nvehicle-002\tdevice\n", "", "--source=vehicle-001");
        expect("vehicle-001\toffline\n", "vehicle-001", "not an authorized");
        expect("vehicle-001\tunauthorized\n", "vehicle-002", "not an authorized");
        expect("vehicle-001\tdevice\n", "10.0.9.9:5555", "connecting the network vehicle");

        // A failing adb binary reports the unavailable platform tools.
        write_fake_adb(work, "fail\n");
        bool unavailable = false;
        try {
            (void)voyemu::cli::resolve_command_device(adb, work, "vehicle-001");
        } catch (const voyemu::cli::LocalizedError &error) {
            unavailable = std::string(error.code()) == "SOURCE_ADB" &&
                          error.render(voyemu::cli::Language::english).find("could not run") !=
                                  std::string::npos;
        }

        require(unavailable, "a failing adb did not report its platform tools");

        // Local source errors never reach that adb: the counter of the fake stays at zero for the
        // paths of the help that name no kit, archive or vehicle.
        write_fake_adb(work, "vehicle-001\tdevice\n");
        rejected("update.zip", false, "SOURCE_PATH:");
        rejected("update.zip", true, "SOURCE_PATH:");
        rejected("present-update.ZIP", true, "SOURCE_PATH:");
        rejected("--bad", true, "SOURCE_");
        rejected("has space", true, "SOURCE_ARGUMENT:");
        rejected("10.0.0.5:99999", true, "SOURCE_ARGUMENT:");
        require(fake_adb_calls(work) == 0, "a local source resolution made " +
                                                   std::to_string(fake_adb_calls(work)) +
                                                   " adb calls");
    }

    std::cout << "source selection resolves archives, kits, libraries and vehicles\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

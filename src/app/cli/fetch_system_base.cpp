#include "fetch_system_base.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "ext4_image.hpp"
#include "import_scope.hpp"
#include "os/fs.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "system_base.hpp"
#include <chrono>
#include <exception>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>
#include <thread>
namespace voyemu {
namespace {
// The bound of a system partition image, as build bounds the base.
constexpr std::uint64_t partition_limit = 8ULL << 30;

void fail(const std::string &message) {
    throw VoyemuError("SYSTEM_BASE", message);
}

std::string trim(std::string value) {
    while (!value.empty() &&
           (value.back() == '\n' || value.back() == '\r' || value.back() == ' ')) {
        value.pop_back();
    }

    return value;
}
} // namespace

void stage_system_base(const Json &definition, const std::string &profile_name,
                       const std::filesystem::path &image, const std::string &image_sha256,
                       std::string_view source, const std::filesystem::path &staged) {
    const auto declaration = android_system_base(definition);

    if (declaration.is_null()) {
        fail("profile declares no system base");
    }

    progress::block();
    progress::Meter checking("fetch_system_manifest", {{"profile_name", profile_name}});
    std::string digest = image_sha256;
    const auto manifest = system_base_manifest_text(
            read_pinned_ext4_tree(image, image_sha256,
                                  {[&checking](std::uint64_t total) {
                                       checking.length(total);
                                   },
                                   [&checking](std::uint64_t block) {
                                       checking.advance(block);
                                   }},
                                  image_sha256.empty() ? &digest : nullptr));

    // The update archive is pinned by its SHA-256, so only a vehicle can differ from the profile.
    if (sha256_bytes(manifest) != declaration.at("manifest_sha256").get<std::string>()) {
        if (source != "vehicle") {
            fail("fetched system base differs from the profile pin");
        }

        throw cli::LocalizedError("SYSTEM_BASE", "error.system_base_differs",
                                  {{"profile_name", profile_name}});
    }

    checking.finish();
    ensure_private_directory(staged);
    const auto bytes = std::filesystem::file_size(image);
    std::filesystem::rename(image, staged / "system.img");
    {
        std::ofstream out(staged / "manifest.tsv", std::ios::binary);
        out << manifest;

        if (!out) {
            fail("system base manifest write failed");
        }
    }
    write_private_json(staged / "receipt.json",
                       {{"schema", 1},
                        {"source", std::string(source)},
                        {"image_sha256", digest},
                        {"image_bytes", bytes},
                        {"manifest_sha256", declaration.at("manifest_sha256")}});
}

void publish_system_base(const std::filesystem::path &root, std::string_view profile,
                         const Json &definition, const std::filesystem::path &staged,
                         const std::filesystem::path &aside) {
    const auto target = android_system_base_directory(root, profile);

    for (const auto &at : os::ancestors(target)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
            fail("linked system base rejected");
        }
    }

    if (cli::ImportIntermediates::active(root, profile)) {
        if (!cli::ImportIntermediates::publish(staged, target) ||
            !resolve_android_system_base(root, profile, definition)) {
            fail("exclusive system base publication failed");
        }

        return;
    }

    const bool retained = std::filesystem::exists(target);
    bool published = false;

    if (retained && !os::rename_exclusive(target, aside)) {
        fail("retained system base cannot move aside");
    }

    try {
        ensure_private_directory(target.parent_path());

        if (!os::rename_exclusive(staged, target)) {
            fail("exclusive system base publication failed");
        }

        published = true;

        if (!resolve_android_system_base(root, profile, definition)) {
            fail("published system base missing");
        }
    } catch (...) {
        std::error_code ignored;

        if (published) {
            std::filesystem::remove_all(target, ignored);
        }

        if (retained) {
            std::filesystem::rename(aside, target, ignored);
        }

        throw;
    }
}

void read_vehicle_system_partition(const std::filesystem::path &adb, const std::string &serial,
                                   const std::filesystem::path &directory,
                                   const std::filesystem::path &image, std::uint64_t reserve) {
    if (std::filesystem::exists(std::filesystem::symlink_status(image))) {
        fail("fresh system partition image required");
    }

    const auto run = [&](std::vector<std::string> arguments, int timeout = 120000) {
        ProcessSpec command;
        command.executable = adb;
        command.arguments = {"-s", serial};
        command.arguments.insert(command.arguments.end(), arguments.begin(), arguments.end());
        command.directory = directory;
        command.output = directory / "adb.log";
        const auto result = execute(command, timeout, 128 * 1024);

        if (result.exit_code || result.timed_out) {
            throw VoyemuError("FETCH_ADB", "vehicle operation failed: " + arguments.front());
        }

        return trim(result.output);
    };
    const auto shell = [&](const std::string &command) {
        return run({"shell", command});
    };
    const bool was_root = shell("id -u") == "0";
    std::exception_ptr primary;

    try {
        if (!was_root) {
            progress::block();
            progress::report("fetch_vehicle_root");
            run({"root"});
            run({"wait-for-device"}, 60000);

            if (shell("id -u") != "0") {
                throw VoyemuError("FETCH_ADB", "root adbd did not engage on the vehicle");
            }
        }

        // The partition mounted as the root of a system-as-root vehicle, or as /system; the last
        // mount of a point covers the earlier ones, such as the initial rootfs.
        const auto mounts = shell("cat /proc/mounts");
        std::string source;

        for (const auto *mount : {"/", "/system"}) {
            std::istringstream lines(mounts);

            for (std::string line; std::getline(lines, line);) {
                std::istringstream fields(line);
                std::string device, point;

                if (fields >> device >> point && point == mount) {
                    source = device;
                }
            }

            if (!source.empty()) {
                break;
            }
        }

        if (source == "/dev/root") {
            const auto suffix = shell("getprop ro.boot.slot_suffix");

            if (!std::regex_match(suffix, std::regex("(_a|_b)?"))) {
                throw cli::LocalizedError("SYSTEM_BASE", "error.system_base_device");
            }

            source = "/dev/block/by-name/system" + suffix;
        }

        if (!std::regex_match(
                    source,
                    std::regex(
                            R"(/dev/block/(dm-[0-9]+|([A-Za-z0-9._-]+/)*by-name/system(_a|_b)?))"))) {
            throw cli::LocalizedError("SYSTEM_BASE", "error.system_base_device");
        }

        const auto device = shell("readlink -f " + source);

        if (!std::regex_match(device, std::regex(R"(/dev/block/[A-Za-z0-9_-]+)"))) {
            throw cli::LocalizedError("SYSTEM_BASE", "error.system_base_device");
        }

        const auto size_text = shell("blockdev --getsize64 " + device);

        if (!std::regex_match(size_text, std::regex("[1-9][0-9]{0,11}"))) {
            throw VoyemuError("FETCH_ADB", "system partition size unreadable");
        }

        const auto size = std::stoull(size_text);

        if (size > partition_limit) {
            throw VoyemuError("FETCH_BOUND", "system partition exceeds the 8 GiB bound");
        }

        if (std::filesystem::space(directory).available < size + reserve) {
            throw VoyemuError("FETCH_SPACE", "acquisition reserve reached");
        }

        // dd writes its record counts to stderr, which exec-out would mix into the image.
        ProcessSpec stream;
        stream.executable = adb;
        stream.arguments = {"-s", serial, "exec-out",
                            "dd if=" + device + " bs=4194304 2>/dev/null"};
        stream.directory = directory;
        stream.output = image;
        progress::block();
        progress::Meter reading("fetch_system_base", {});
        reading.length(size);
        auto child = ChildProcess::launch(stream);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::hours(1);
        std::uint64_t shown = 0;
        const auto advance = [&] {
            std::error_code error;
            const auto now = std::filesystem::file_size(image, error);

            if (!error && now > shown) {
                reading.advance(now - shown);
                shown = now;
            }
        };

        while (child.alive()) {
            if (std::chrono::steady_clock::now() > deadline || shown > size) {
                child.terminate();
                throw VoyemuError("FETCH_ADB", "system partition read did not finish");
            }

            advance();
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }

        advance();

        if (child.exit_code() != 0 || std::filesystem::file_size(image) != size) {
            throw VoyemuError("FETCH_ADB", "system partition read incomplete");
        }
    } catch (...) {
        primary = std::current_exception();
    }

    std::string restore_error;

    if (!was_root) {
        try {
            run({"unroot"});
            run({"wait-for-device"}, 60000);

            if (shell("id -u") == "0") {
                restore_error = "vehicle adbd still runs as root";
            }
        } catch (const std::exception &error) {
            restore_error = std::string("vehicle adbd root state not restored: ") + error.what();
        }
    }

    if (primary) {
        if (restore_error.empty()) {
            std::rethrow_exception(primary);
        }

        try {
            std::rethrow_exception(primary);
        } catch (const std::exception &error) {
            throw VoyemuError("FETCH_ADB", std::string(error.what()) + "; " + restore_error);
        }
    }

    if (!restore_error.empty()) {
        throw VoyemuError("FETCH_ADB", restore_error);
    }
}

bool retained_system_base(const std::filesystem::path &root, std::string_view profile,
                          const std::string &profile_name, const Json &definition) {
    std::optional<AndroidSystemBase> retained;

    try {
        retained = resolve_android_system_base(root, profile, definition);
    } catch (const VoyemuError &) { /* Ignored: an invalid retained base is fetched again. */
    }

    if (!retained) {
        return false;
    }

    progress::block();
    progress::Meter checking("verify", {{"label", "originals"}, {"version", profile_name}});
    checking.length(std::filesystem::file_size(retained->image));

    if (sha256_file(retained->image, [&checking](std::uint64_t block) {
            checking.advance(block);
        }) != retained->image_sha256) {
        return false;
    }

    checking.finish();

    return true;
}

void fetch_vehicle_system_base(const std::filesystem::path &root, std::string_view profile,
                               const std::string &profile_name, const Json &definition,
                               const std::function<std::filesystem::path()> &adb,
                               const std::string &serial, std::uint64_t reserve) {
    if (retained_system_base(root, profile, profile_name, definition)) {
        return;
    }

    const auto program = adb();
    const auto stage = root / ".local/build/tmp" / ("system-base-" + random_token());
    ensure_private_directory(stage);
    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{stage};
    read_vehicle_system_partition(program, serial, stage, stage / "system.img", reserve);
    stage_system_base(definition, profile_name, stage / "system.img", {}, "vehicle",
                      stage / "publish");
    publish_system_base(root, profile, definition, stage / "publish", stage / "retained");
}
} // namespace voyemu

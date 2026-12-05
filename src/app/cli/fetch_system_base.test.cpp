#include "fetch_system_base.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "ext4_fixture.hpp"
#include "ext4_image.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "system_base.hpp"
#include <fstream>
#include <functional>
#include <iostream>
using namespace voyemu;

static void check(bool value, const char *why) {
    if (!value) {
        throw std::runtime_error(why);
    }
}

static void write(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary);

    out << bytes;
    check(bool(out), "could not write a fixture file");
}

static std::string content(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), {}};
}

// The error code of call, or empty when it returns.
static std::string failure(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::exception &error) {
        return std::string(message_code(error.what()));
    }

    return {};
}

int main() {
    try {
        const auto root = std::filesystem::absolute(".local/build/tmp/fetch-system-base-test-" +
                                                    random_token());
        ensure_private_directory(root);
        const std::string profile = "test-system-base";
        // The archive image and the partition of the vehicle hold the same file system; the
        // partition is larger than the file system, so their bytes and SHA-256 differ.
        const auto archive = ext4_fixture::build(
                {{"/system/build.prop", "ro.build=1\n"}, {"/system/bin/logd", "logd"}});
        const auto partition = archive + std::string(64 * 1024, '\0');
        write(root / "archive.img", archive);
        const auto manifest = system_base_manifest_text(
                read_pinned_ext4_tree(root / "archive.img", sha256_bytes(archive)));
        Json definition = {{"android",
                            {{"system_base",
                              {{"manifest_sha256", sha256_bytes(manifest)},
                               {"removed_services", Json::array()}}}}}};
        // A differing pin stages nothing and keeps the image.
        auto other = definition;
        other["android"]["system_base"]["manifest_sha256"] = std::string(64, 'a');
        write(root / "vehicle.img", partition);
        check(failure([&] {
                  stage_system_base(other, profile, root / "vehicle.img", {}, "vehicle",
                                    root / "staged-other");
              }) == "SYSTEM_BASE" &&
                      !std::filesystem::exists(root / "staged-other") &&
                      std::filesystem::exists(root / "vehicle.img"),
              "a differing system base was staged");
        // The vehicle image with its own SHA-256 is the same base as the archive image.
        stage_system_base(definition, profile, root / "vehicle.img", {}, "vehicle",
                          root / "staged");
        const auto receipt = read_private_json(root / "staged/receipt.json");
        check(receipt.at("source") == "vehicle" &&
                      receipt.at("image_sha256") == sha256_bytes(partition) &&
                      receipt.at("image_bytes") == partition.size() &&
                      content(root / "staged/manifest.tsv") == manifest &&
                      content(root / "staged/system.img") == partition,
              "the vehicle system base differs from the archive base");
        // Publication replaces a retained base; a publication that fails returns the retained one.
        publish_system_base(root, profile, definition, root / "staged", root / "aside");
        const auto directory = android_system_base_directory(root, profile);
        check(resolve_android_system_base(root, profile, definition).has_value() &&
                      !std::filesystem::exists(root / "staged"),
              "the staged system base was not published");
        check(failure([&] {
                  publish_system_base(root, profile, definition, root / "missing",
                                      root / "aside-2");
              }) == "SYSTEM_BASE" &&
                      content(directory / "system.img") == partition &&
                      resolve_android_system_base(root, profile, definition).has_value(),
              "a failed publication lost the retained system base");

        // A shell script stands in for adb on hosts whose executables are not PE files.
        if (os::executable_format != "PE") {
            // A fake adb stands in for the vehicle: root state, mounts, the partition and its read.
            const auto state = root / "adb-state";
            ensure_private_directory(state);
            write(state / "image", partition);
            write(state / "size", std::to_string(partition.size()) + "\n");
            const auto adb = root / "adb";
            write(adb,
                  "#!/bin/sh\nS='" + state.string() +
                          "'\nshift 2\n"
                          "case \"$1\" in\n"
                          "root) [ -e \"$S/noroot\" ] || : > \"$S/root\";;\n"
                          "unroot) rm -f \"$S/root\";;\n"
                          "wait-for-device) ;;\n"
                          "shell) case \"$2\" in\n"
                          "  'id -u') if [ -e \"$S/root\" ]; then echo 0; else echo 2000; fi;;\n"
                          "  'cat /proc/mounts') cat \"$S/mounts\";;\n"
                          "  'getprop ro.boot.slot_suffix') echo _a;;\n"
                          "  'readlink -f /dev/block/by-name/system_a') [ -e \"$S/root\" ] && "
                          "echo /dev/block/sde12;;\n"
                          "  'blockdev --getsize64 /dev/block/sde12') [ -e \"$S/root\" ] && "
                          "cat \"$S/size\";;\n"
                          "  *) exit 1;;\n"
                          "  esac;;\n"
                          "exec-out) [ -e \"$S/root\" ] || exit 1\n"
                          "  [ \"$2\" = 'dd if=/dev/block/sde12 bs=4194304 2>/dev/null' ] || exit 1\n"
                          "  if [ -e \"$S/short\" ]; then head -c 1000 \"$S/image\"; else cat "
                          "\"$S/image\"; fi;;\n"
                          "*) exit 1;;\n"
                          "esac\n");
            std::filesystem::permissions(adb, std::filesystem::perms::owner_all);
            const auto read = [&](const std::string &name) {
                return failure([&] {
                    read_vehicle_system_partition(adb, "vehicle-1", root, root / name, 0);
                });
            };
            write(state / "mounts", "rootfs / rootfs ro 0 0\n/dev/root / ext4 ro 0 0\n");
            // An unrooted vehicle is read as root and returns to an unrooted adbd.
            check(read("read.img") == "" && content(root / "read.img") == partition &&
                          !std::filesystem::exists(state / "root"),
                  "the vehicle partition read differs or left a root adbd");
            // A vehicle that already runs a root adbd keeps it.
            write(state / "root", "");
            check(read("rooted.img") == "" && std::filesystem::exists(state / "root"),
                  "a rooted vehicle lost its root adbd");
            std::filesystem::remove(state / "root");
            // A short read, an unknown device and a root adbd that does not engage fail, and each
            // returns the vehicle to an unrooted adbd.
            write(state / "short", "");
            check(read("short.img") == "FETCH_ADB" && !std::filesystem::exists(state / "root"),
                  "a short partition read was accepted or left a root adbd");
            std::filesystem::remove(state / "short");
            write(state / "mounts", "tmpfs / tmpfs rw 0 0\n");
            check(read("unknown.img") == "SYSTEM_BASE" && !std::filesystem::exists(state / "root"),
                  "an unknown system device was read or left a root adbd");
            write(state / "mounts", "/dev/root / ext4 ro 0 0\n");
            write(state / "noroot", "");
            check(read("noroot.img") == "FETCH_ADB", "a vehicle without a root adbd was read");
            std::filesystem::remove(state / "noroot");
            // The vehicle fetch publishes the base with a vehicle receipt, and a retained base that
            // matches its receipt is kept without contacting the vehicle.
            const std::string vehicle_profile = "test-vehicle-system-base";
            fetch_vehicle_system_base(
                    root, vehicle_profile, vehicle_profile, definition,
                    [&] {
                        return adb;
                    },
                    "vehicle-1", 0);
            const auto fetched = resolve_android_system_base(root, vehicle_profile, definition);
            check(fetched.has_value() &&
                          read_private_json(android_system_base_directory(root, vehicle_profile) /
                                            "receipt.json")
                                          .at("source") == "vehicle" &&
                          !std::filesystem::exists(state / "root"),
                  "the vehicle system base was not published");
            fetch_vehicle_system_base(
                    root, vehicle_profile, vehicle_profile, definition,
                    [&]() -> std::filesystem::path {
                        throw std::runtime_error("the vehicle was contacted for a retained base");
                    },
                    "vehicle-1", 0);
        }

        std::filesystem::remove_all(root);
        std::cout
                << "system base staging, publication with rollback and vehicle partition read passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

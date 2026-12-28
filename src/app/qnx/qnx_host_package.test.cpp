#include "qnx_host_package.hpp"
#include "os/platform.hpp"
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace voyemu;

void check(bool value, const std::string &message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string failure(const std::function<void()> &work) {
    try {
        work();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
}

void text(const std::filesystem::path &file, const std::string &value) {
    ensure_private_directory(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << value;
}

// The payload files that the Linux recipe fixture expects.
void linux_payload(const std::filesystem::path &payload) {
    text(payload / "qemu-system-aarch64", "engine");
    text(payload / "COPYING", "GPL");
    text(payload / "licenses/LGPL-2.1.txt", "LGPL");
    text(payload / "licenses/zlib-LICENSE", "zlib");
    text(payload / "licenses/glib-COPYING", "glib");
}
} // namespace

// The test executable stands in for the engine of the packaging: it answers the version and the
// file backend probes as QEMU does.
int main(int argc, char **argv) {
    if (argc == 2 && std::string(argv[1]) == "--version") {
        std::cout << "QEMU emulator version 11.1.2\n";

        return 0;
    }

    if (argc == 3 && std::string(argv[1]) == "-object" && std::string(argv[2]) == "help") {
        std::cout << "List of user creatable objects:\n  memory-backend-file\n";

        return 0;
    }

    try {
        const auto jobs = std::filesystem::current_path() / ".local" / "work" / "tmp";
        std::filesystem::create_directories(jobs);
        const auto root =
                std::filesystem::canonical(jobs) /
                ("voyemu-qnx-host-package-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(root);
        struct Cleanup {
            std::filesystem::path root;

            ~Cleanup() {
                std::error_code error;
                std::filesystem::remove_all(root, error);
            }
        } cleanup{root};
        const Json linux_recipe = {
                {"version", "11.1.2"},
                {"dependencies",
                 {{"zlib", {{"notices", {"LICENSE"}}}}, {"glib", {{"notices", {"COPYING"}}}}}},
                {"system_libraries", Json::array()}};

        // Linux names every notice in its recipe; the payload holds exactly the engine and the
        // licenses.
        const auto payload = root / "payload";
        linux_payload(payload);
        check(failure([&] {
                  check_qnx_host_payload_files(linux_recipe, payload);
              }).empty(),
              "complete Linux payload accepted");
        std::filesystem::remove(payload / "licenses/glib-COPYING");
        check(failure([&] {
                  check_qnx_host_payload_files(linux_recipe, payload);
              }).find("engine payload file missing: licenses/glib-COPYING") != std::string::npos,
              "missing Linux notice rejected");
        text(payload / "licenses/glib-COPYING", "glib");
        text(payload / "licenses/extra.txt", "extra");
        check(failure([&] {
                  check_qnx_host_payload_files(linux_recipe, payload);
              }).find("unexpected engine payload file: licenses/extra.txt") != std::string::npos,
              "unexpected payload file rejected");
        std::filesystem::remove(payload / "licenses/extra.txt");

        if (!os::host_windows) {
            std::filesystem::create_symlink("COPYING", payload / "licenses/link");
            check(failure([&] {
                      check_qnx_host_payload_files(linux_recipe, payload);
                  }).find("ordinary engine payload files required") != std::string::npos,
                  "linked payload file rejected");
            std::filesystem::remove(payload / "licenses/link");
        }

        // A notice in a subdirectory of the source archive keeps its file name, a dependency
        // needs at least one notice and two notices of one dependency need distinct names.
        const Json macos_recipe = {
                {"version", "11.1.2"},
                {"dependencies",
                 {{"gettext", {{"notices", {"COPYING", "gettext-runtime/intl/COPYING.LIB"}}}},
                  {"pcre2", {{"notices", Json::array()}}}}}};
        const auto macos = root / "macos";
        text(macos / "qemu-system-aarch64", "engine");
        text(macos / "COPYING", "GPL");
        text(macos / "licenses/LGPL-2.1.txt", "LGPL");
        text(macos / "licenses/gettext-COPYING", "GPL");
        text(macos / "licenses/gettext-COPYING.LIB", "LGPL");
        check(failure([&] {
                  check_qnx_host_payload_files(macos_recipe, macos);
              }).find("license notice missing: pcre2") != std::string::npos,
              "dependency without a notice rejected");
        auto noticed = macos_recipe;
        noticed["dependencies"]["pcre2"]["notices"] = Json::array({"LICENCE.md"});
        text(macos / "licenses/pcre2-LICENCE.md", "pcre2");
        check(failure([&] {
                  check_qnx_host_payload_files(noticed, macos);
              }).empty(),
              "notices of nested source paths accepted");
        noticed["dependencies"]["pcre2"]["notices"] = Json::array({"LICENCE.md", "doc/LICENCE.md"});
        check(failure([&] {
                  check_qnx_host_payload_files(noticed, macos);
              }).find("license notice name repeated") != std::string::npos,
              "repeated notice name rejected");

        // The payload is checked only on the host of the engine, and its tree never replaces one.
        const Json catalog = {{"linux_x64", linux_recipe}, {"macos_arm64", macos_recipe}};
        const auto other = os::dependency_host == "linux/x64" ? "macos-arm64" : "linux-x64";
        check(failure([&] {
                  package_qnx_host(catalog, other, payload, root / "other");
              }).find("the engine is checked on its own host") != std::string::npos,
              "engine checked on another host rejected");
        check(!failure([&] {
                   package_qnx_host(catalog, "windows-x64", payload, root / "windows");
               }).empty(),
              "Windows engine refused by the POSIX packaging");

        if (os::dependency_host == "linux/x64") {
            // A non-ELF engine fails the runtime closure check before any tree exists.
            check(failure([&] {
                      package_qnx_host(catalog, "linux-x64", payload, root / "script");
                  }).find("x86-64 ELF executable required") != std::string::npos &&
                          !std::filesystem::exists(root / "script") &&
                          !std::filesystem::exists(payload / "qnx-host.json"),
                  "non-ELF engine rejected");
            // This executable as the engine: its libraries are the system libraries of the fixture.
            const auto self = std::filesystem::canonical("/proc/self/exe");
            auto recipe = linux_recipe;

            for (const auto &name : qnx_host_elf_needed(self)) {
                recipe["system_libraries"].push_back(name);
            }

            std::filesystem::remove(payload / "qemu-system-aarch64");
            std::filesystem::copy_file(self, payload / "qemu-system-aarch64");
            std::filesystem::permissions(payload / "qemu-system-aarch64",
                                         std::filesystem::perms::owner_all);
            auto narrowed = catalog;
            narrowed["linux_x64"]["system_libraries"] = Json::array({"libnothing.so.1"});

            if (!qnx_host_elf_needed(self).empty()) {
                check(failure([&] {
                          package_qnx_host(narrowed, "linux-x64", payload, root / "closure");
                      }).find("non-system runtime dependency rejected") != std::string::npos,
                      "non-system library rejected");
            }

            auto current = catalog;
            current["linux_x64"] = recipe;
            const auto tree = root / "tree";
            package_qnx_host(current, "linux-x64", payload, tree);
            const auto receipt = read_private_json(tree / "qnx-host.json");
            check(receipt.at("component_sha256") == sha256_bytes(recipe.dump()) &&
                          receipt.at("recipe") == recipe &&
                          receipt.at("executable_sha256") ==
                                  sha256_file(payload / "qemu-system-aarch64") &&
                          receipt.at("system_only_runtime") == true &&
                          std::filesystem::is_regular_file(tree / "SOURCE-INFO.txt") &&
                          std::filesystem::is_regular_file(tree / "licenses/zlib-LICENSE"),
                  "asset tree holds the installation record, the source information and the payload");
            check(failure([&] {
                      package_qnx_host(current, "linux-x64", payload, tree);
                  }).find("new asset tree path required") != std::string::npos,
                  "existing asset tree kept");
            // The packed tree installs as deps installs it; an asset of another recipe does not.
            const auto asset = root / "qnx-host-linux-x64.zip";
            write_qnx_host_asset(payload, asset, true, "linux-x64");
            check(check_qnx_host_asset(current, "linux-x64", asset) ==
                          sha256_file(payload / "qemu-system-aarch64"),
                  "packed asset installs its engine");
            check(!failure([&] {
                       check_qnx_host_asset(catalog, "linux-x64", asset);
                   }).empty(),
                  "asset of another recipe rejected");
        }

        std::cout << "QNX engine payload checks and release packaging passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

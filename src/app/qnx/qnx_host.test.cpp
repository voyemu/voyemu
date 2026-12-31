#include "qnx_host.hpp"
#include "host_refresh.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "qnx_host_build_diagnostics.hpp"
#include "qnx_host_internal.hpp"
#include "qnx_host_package.hpp"
#include "qnx_host_prebuilt.hpp"
#include "qnx_host_windows.hpp"
#include "qnx_host_windows_cache.hpp"
#include "qnx_process_ram.hpp"
#include "quickboot.hpp"
#include "session.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
using namespace voyemu;

static void check(bool ok, const char *message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

static std::string failure(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
}

// Developer packaging only: unlike --source-root this verifies an existing installation and
// never compiles QEMU. Two identical packages are not evidence of two independent builds.
static Json pack_installed(const Json &catalog, const std::string &section, const Json &prebuilt,
                           const std::filesystem::path &directory,
                           const std::filesystem::path &output) {
    check(section == "macos_arm64" || section == "linux_x64" || section == "windows_file_backend",
          "known installed engine recipe required");
    check(directory.is_absolute() && std::filesystem::canonical(directory) == directory &&
                  std::filesystem::is_directory(std::filesystem::symlink_status(directory)),
          "canonical installed engine directory required");
    check(output.is_absolute() && !std::filesystem::exists(std::filesystem::symlink_status(output)),
          "new absolute engine archive path required");
    const auto &component = catalog.at(section);
    const auto pin = sha256_bytes(component.dump());
    const auto receipt = read_private_json(directory / "qnx-host.json", 128 * 1024);
    const auto archive = receipt.value("archive_sha256", std::string{});
    const bool windows_source = section == "windows_file_backend" && archive.empty();
    const auto base = directory.parent_path().parent_path().parent_path();
    const auto root = windows_source ? base.parent_path() : base;
    check(windows_source ? directory.parent_path() == root / ".local/work/tmp"
                         : prebuilt.is_object() && prebuilt.at("sha256") == archive,
          "source product or independently selected asset required");
    const std::string system = section == "macos_arm64" ? "macos"
                               : section == "linux_x64" ? "linux"
                                                        : "windows";
    check(windows_source ? directory.filename() == "qnx-host-windows-source-11.1.2-" + pin
                         : directory == prebuilt_qnx_directory(root, component, system, archive),
          "installed engine directory does not name its recipe");
    Json identities = Json::object();

    for (const auto &entry : std::filesystem::recursive_directory_iterator(directory)) {
        check(!entry.is_symlink() && (entry.is_directory() || entry.is_regular_file()),
              "ordinary installed engine entries required");

        if (entry.is_regular_file()) {
            const auto name = entry.path().lexically_relative(directory).generic_string();
            identities[name] = cache_file_identity(entry.path());
        }
    }

    check(receipt.at("schema") == 1 && receipt.at("component_sha256") == pin &&
                  receipt.at("recipe") == component,
          "installed engine recipe differs");
    const bool windows = section == "windows_file_backend";

    if (windows_source) {
        validate_installed_windows_source(directory, root, component);
        write_qnx_host_asset(directory, output, false, "windows-x64");
    } else {
        const auto plan = qnx_host_files(root, component, system, archive);
        verify_qnx_installation(root, plan);

        if (!windows) {
            check(plan.files.contains("COPYING") && plan.files.contains("licenses/LGPL-2.1.txt") &&
                          (section != "macos_arm64" ||
                           component.at("system_only_runtime") == true) &&
                          receipt.at("system_only_runtime") == true,
                  "installed engine payload differs");

            if (section == "linux_x64") {
                const auto &allowed = component.at("system_libraries");

                for (const auto &name : qnx_host_elf_needed(plan.engine / plan.binary)) {
                    check(std::find(allowed.begin(), allowed.end(), name) != allowed.end(),
                          "non-system installed engine dependency rejected");
                }
            }
        }

        struct Stage {
            std::filesystem::path path;

            ~Stage() {
                std::error_code error;
                std::filesystem::remove_all(path, error);
            }
        } stage{tool_stage(root)};
        const auto tree = stage.path / "tree";
        export_qnx_host_tree(root, component, system, archive, tree);
        std::filesystem::remove(tree / "SOURCE-INFO.txt");
        write_qnx_host_asset(tree, output, !windows, qnx_asset_host(system));
        verify_qnx_installation(root, plan);
    }

    try {
        Json after = Json::object();

        for (const auto &entry : std::filesystem::recursive_directory_iterator(directory)) {
            check(!entry.is_symlink() && (entry.is_directory() || entry.is_regular_file()),
                  "installed engine entry changed during packaging");

            if (entry.is_regular_file()) {
                const auto name = entry.path().lexically_relative(directory).generic_string();
                after[name] = cache_file_identity(entry.path());
            }
        }

        check(after == identities, "installed engine changed during packaging");
    } catch (...) {
        std::filesystem::remove(output);
        throw;
    }

    return {{"section", section},
            {"archive", output.string()},
            {"sha256", sha256_file(output)},
            {"bytes", std::filesystem::file_size(output)},
            {"recipe_sha256", pin},
            {"independent_builds_verified", false}};
}

static void pack_installed_tests(const std::filesystem::path &root) {
    const Json recipe{{"version", "11.1.2"}, {"system_only_runtime", true}};
    const Json catalog{{"macos_arm64", recipe}};
    const auto payload = root / "posix-payload";

    ensure_private_directory(payload / "licenses");

    for (const auto &name : {"qemu-system-aarch64", "COPYING", "licenses/LGPL-2.1.txt"}) {
        std::ofstream file(payload / name, std::ios::binary);
        file << name << '\n';
    }

    write_private_json(payload / "qnx-host.json",
                       {{"schema", 1},
                        {"recipe", recipe},
                        {"component_sha256", sha256_bytes(recipe.dump())},
                        {"executable_sha256", sha256_file(payload / "qemu-system-aarch64")},
                        {"system_only_runtime", true}});
    const auto asset = root / "posix.zip";
    write_qnx_host_asset(payload, asset, true, "macos-arm64");
    const auto archive = sha256_file(asset);
    ensure_private_directory(pinned_asset_cache(root));
    std::filesystem::copy_file(asset, tool_file(root, archive));
    const Json pin{{"sha256", archive}, {"url", "https://example.invalid/posix.zip"}};
    install_prebuilt_qnx_host(root, recipe, pin, "macos", true, 0);
    const auto plan = qnx_host_files(root, recipe, "macos", archive);
    const auto directory = plan.record;
    const auto receipt = plan.receipt;
    bool refused = false;
    try {
        pack_installed(catalog, "macos_arm64", Json{{"sha256", sha256_bytes("wrong pin")}},
                       directory, root / "wrong.zip");
    } catch (const std::exception &) {
        refused = true;
    }

    check(refused && !std::filesystem::exists(root / "wrong.zip"),
          "local receipt selected its own archive");
    const auto first = pack_installed(catalog, "macos_arm64", pin, directory, root / "first.zip");
    const auto again = pack_installed(catalog, "macos_arm64", pin, directory, root / "again.zip");
    check(first.at("sha256") == again.at("sha256") &&
                  first.at("independent_builds_verified") == false,
          "installed engine packaging is deterministic, not a source rebuild");
    auto reject = [&](const std::function<void()> &alter, const std::function<void()> &restore) {
        alter();
        bool failed = false;
        try {
            pack_installed(catalog, "macos_arm64", pin, directory, root / "rejected.zip");
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed && !std::filesystem::exists(root / "rejected.zip"),
              "stale or aliased installation must not produce an archive");
        restore();
    };
    reject(
            [&] {
                auto stale = receipt;
                stale["recipe"]["version"] = "stale";
                write_private_json(directory / "qnx-host.json", stale);
            },
            [&] {
                write_private_json(directory / "qnx-host.json", receipt);
            });
    reject(
            [&] {
                std::ofstream file(plan.engine / "qemu-system-aarch64", std::ios::app);
                file << "changed";
            },
            [&] {
                std::ofstream file(plan.engine / "qemu-system-aarch64", std::ios::trunc);
                file << "qemu-system-aarch64\n";
            });
    reject(
            [&] {
                std::filesystem::create_hard_link(qnx_host_member(root, plan, "COPYING"),
                                                  root / "alias");
            },
            [&] {
                std::filesystem::remove(root / "alias");
            });
    reject(
            [&] {
                std::filesystem::create_symlink(qnx_host_member(root, plan, "COPYING"),
                                                directory / "link");
            },
            [&] {
                std::filesystem::remove(directory / "link");
            });
}

static void pack_windows_source_tests(const std::filesystem::path &root) {
    auto recipe = qnx_host_catalog().at("windows_file_backend");
    std::map<std::string, std::string> payload;
    Json actual = Json::object();

    for (auto &[name, spec] : recipe.at("verified_runtime").at("files").items()) {
        const auto bytes = name + "\n";
        payload[name] = bytes;
        actual[name] = {{"bytes", bytes.size()}, {"sha256", sha256_bytes(bytes)}};

        if (name != "qemu-system-aarch64.exe") {
            spec = actual.at(name);
        }
    }

    const auto pin = sha256_bytes(recipe.dump());
    const Json catalog{{"windows_file_backend", recipe}};
    const auto directory = root / ".local/work/tmp" / ("qnx-host-windows-source-11.1.2-" + pin);
    const auto write = [&](const std::string &name, const std::string &bytes) {
        ensure_private_directory((directory / name).parent_path());
        std::ofstream file(directory / name, std::ios::binary | std::ios::trunc);
        file << bytes;
    };

    for (const auto &[name, bytes] : payload) {
        write(name, bytes);
    }

    const Json receipt{{"schema", 1},
                       {"recipe", recipe},
                       {"component_sha256", pin},
                       {"files", actual},
                       {"executable_sha256", actual.at("qemu-system-aarch64.exe").at("sha256")}};
    write_private_json(directory / "qnx-host.json", receipt);
    const auto first = pack_installed(catalog, "windows_file_backend", nullptr, directory,
                                      root / "windows-source-first.zip");
    const auto again = pack_installed(catalog, "windows_file_backend", nullptr, directory,
                                      root / "windows-source-again.zip");
    const auto asset = root / "windows-source-first.zip";
    const auto sha = sha256_file(asset);
    check(first.at("sha256") == again.at("sha256") &&
                  first.at("independent_builds_verified") == false &&
                  read_pinned_zip_entry(asset, sha, "qemu-system-aarch64.exe", 4096) ==
                          payload.at("qemu-system-aarch64.exe") &&
                  receipt.at("executable_sha256") != recipe.at("verified_runtime")
                                                             .at("files")
                                                             .at("qemu-system-aarch64.exe")
                                                             .at("sha256") &&
                  read_pinned_zip_entry(asset, sha, "SOURCE-INFO.txt", 4096) ==
                          qnx_host_source_info("windows-x64") &&
                  pinned_zip_inventory(asset, sha).size() == actual.size() + 1 &&
                  !std::filesystem::exists(directory / "SOURCE-INFO.txt"),
          "Windows source installation packs its actual engine, strict closure and source metadata");
    auto reject = [&](const std::function<void()> &alter, const std::function<void()> &restore) {
        alter();
        bool failed = false;
        try {
            pack_installed(catalog, "windows_file_backend", nullptr, directory,
                           root / "windows-source-rejected.zip");
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed && !std::filesystem::exists(root / "windows-source-rejected.zip"),
              "stale or changed Windows source payload must not produce an archive");
        restore();
    };
    reject(
            [&] {
                auto stale = receipt;
                stale["recipe"]["version"] = "stale";
                write_private_json(directory / "qnx-host.json", stale);
            },
            [&] {
                write_private_json(directory / "qnx-host.json", receipt);
            });
    reject(
            [&] {
                auto stale = receipt;
                stale["archive_sha256"] = std::string(64, 'a');
                write_private_json(directory / "qnx-host.json", stale);
            },
            [&] {
                write_private_json(directory / "qnx-host.json", receipt);
            });
    reject(
            [&] {
                std::filesystem::create_hard_link(directory / "zlib1.dll",
                                                  root / "windows-source-alias");
            },
            [&] {
                std::filesystem::remove(root / "windows-source-alias");
            });
    reject(
            [&] {
                write("foreign.dll", "foreign\n");
            },
            [&] {
                std::filesystem::remove(directory / "foreign.dll");
            });
    reject(
            [&] {
                auto changed = payload.at("qemu-system-aarch64.exe");
                changed[0] = '!';
                write("qemu-system-aarch64.exe", changed);
            },
            [&] {
                write("qemu-system-aarch64.exe", payload.at("qemu-system-aarch64.exe"));
            });
    reject(
            [&] {
                auto changed = payload.at("zlib1.dll");
                changed[0] = '!';
                write("zlib1.dll", changed);
            },
            [&] {
                write("zlib1.dll", payload.at("zlib1.dll"));
            });
    reject(
            [&] {
                std::filesystem::create_hard_link(directory / "qemu-system-aarch64.exe",
                                                  root / "windows-source-alias");
            },
            [&] {
                std::filesystem::remove(root / "windows-source-alias");
            });
}

static Json fixture_asset(const std::filesystem::path &root, const Json &recipe) {
    const auto payload = root / "fixture-asset";

    ensure_private_directory(payload);
    write_private_json(payload / "qemu-system-aarch64", {{"fixture", true}});
    write_private_json(payload / "qnx-host.json",
                       {{"schema", 1},
                        {"recipe", recipe},
                        {"component_sha256", sha256_bytes(recipe.dump())},
                        {"executable_sha256", sha256_file(payload / "qemu-system-aarch64")}});
    const auto zip = root / "fixture.zip";
    write_qnx_host_asset(payload, zip, true,
                         os::platform_name == "macOS" ? "macos-arm64" : "linux-x64");
    const auto sha = sha256_file(zip);
    ensure_private_directory(pinned_asset_cache(root));
    std::filesystem::copy_file(zip, tool_file(root, sha));

    return {{"sha256", sha}, {"url", "https://example.invalid/fixture.zip"}};
}

static Json fixture_factory(const std::filesystem::path &root, const Json &pin) {
    if constexpr (!os::host_windows) {
        Json angle_pins = Json::object();

        for (const auto *name : {"libEGL", "libGLESv2"}) {
            const auto path = std::string("emulator/lib64/gles_angle/") + name +
                              std::string(os::shared_library_suffix);
            angle_pins[path] = sha256_file(root / ".local/toolchains/native-sdk" / path);
        }

        return prepare_posix_factory(root, QnxEngineMode::Offline, pin, angle_pins);
    }

    throw std::logic_error("POSIX fixture");
}

static void posix_factory_version_transition(const std::filesystem::path &root,
                                             const Json &catalog) {
    const bool macos = os::platform_name == "macOS";
    const std::string section = macos ? "macos_arm64" : "linux_x64",
                      prefix = macos ? "qnx-host-macos-" : "qnx-host-linux-";
    const auto toolchains = root / ".local/toolchains",
               angle = toolchains / "native-sdk/emulator/lib64/gles_angle";

    ensure_private_directory(angle);
    write_private_json(root / "voyemu", {{"launcher", true}});

    for (const auto *name : {"libEGL", "libGLESv2"}) {
        write_private_json(angle / (std::string(name) + std::string(os::shared_library_suffix)),
                           {{"angle", name}});
    }

    const auto materialize = [&](const Json &recipe, const std::string &archive,
                                 const std::string &identity) {
        const auto version = recipe.at("version").get<std::string>();
        const auto directory = toolchains /
                               (prefix + version + "-" +
                                qnx_host_cache_key(identity, archive, macos ? "macos" : "linux"));
        ensure_private_directory(directory);
        const auto engine = directory / "qemu-system-aarch64";
        write_private_json(engine, {{"engine", version}});
        write_private_json(directory / "qnx-host.json",
                           {{"schema", 1},
                            {"recipe", recipe},
                            {"component_sha256", sha256_bytes(recipe.dump())},
                            {"archive_sha256", archive},
                            {"executable_sha256", sha256_file(engine)}});

        return engine;
    };
    const auto &current = catalog.at(section);
    const auto fixture_pin = fixture_asset(root, current);
    const auto archive = fixture_pin.at("sha256").get<std::string>();
    const auto plan = qnx_host_files(root, current, macos ? "macos" : "linux", archive);
    const auto selected = plan.engine / plan.binary;
    const auto bindings = qnx_host_bindings_path(root);
    const auto current_binding = fixture_factory(root, fixture_pin);
    check(current_binding.at("qnx_qemu") == selected.string(), "fixture engine selection differs");

    // Verify both moving forward and selecting the earlier installed release after rollback.
    for (const auto *version : {"10.0.0", "99.0.0"}) {
        auto previous_recipe = current;
        previous_recipe["version"] = version;
        const auto previous = materialize(previous_recipe, std::string(64, 'a'),
                                          qnx_host_recipe_identity(previous_recipe));
        const auto receipt = previous.parent_path() / "qnx-host.json";
        const auto receipt_sha = sha256_file(receipt);
        const auto engine_sha = sha256_file(previous);
        auto prior = current_binding;
        prior["qnx_qemu"] = previous.string();
        prior["pins"][0] = {{"path", previous.string()}, {"sha256", engine_sha}};
        prior["factory"]["component_sha256"] = qnx_host_recipe_identity(previous_recipe);
        prior["factory"]["engine_receipt_sha256"] = receipt_sha;
        write_private_json(bindings, prior);
        const auto prior_sha = sha256_file(bindings);

        const auto switched = fixture_factory(root, fixture_pin);
        check(switched == current_binding && read_private_json(bindings) == switched,
              "factory binding did not switch to the selected installed recipe");
        check(sha256_file(toolchains / ("portable-host-" + prior_sha + ".previous.json")) ==
                              prior_sha &&
                      sha256_file(previous) == engine_sha && sha256_file(receipt) == receipt_sha,
              "factory switch did not preserve the previous receipt and engine");
        const auto current_identity = cache_file_identity(bindings);
        check(fixture_factory(root, fixture_pin) == switched &&
                      cache_file_identity(bindings) == current_identity,
              "repeated recipe selection rewrote the factory binding");
    }

    // An earlier launcher identified the same recipe by the digest of all its members and named
    // the engine directory and the marker after that digest.
    const auto earlier_identity = sha256_bytes(current.dump());
    const auto earlier = materialize(current, archive, earlier_identity);
    auto earlier_binding = current_binding;
    earlier_binding["qnx_qemu"] = earlier.string();
    earlier_binding["pins"][0] = {{"path", earlier.string()}, {"sha256", sha256_file(earlier)}};
    earlier_binding["factory"]["component_sha256"] = earlier_identity;
    earlier_binding["factory"]["engine_receipt_sha256"] =
            sha256_file(earlier.parent_path() / "qnx-host.json");
    write_private_json(bindings, earlier_binding);
    const auto earlier_sha = sha256_file(bindings);
    check(fixture_factory(root, fixture_pin) == current_binding &&
                  read_private_json(bindings) == current_binding &&
                  sha256_file(toolchains / ("portable-host-" + earlier_sha + ".previous.json")) ==
                          earlier_sha,
          "factory binding of an earlier recipe identity was not refreshed");
}

int main(int argc, char **argv) {
    try {
        const auto &c = qnx_host_catalog();

        // The qnx-host workflow writes the asset tree of the payload that
        // src/dev/qnx/qnx-host-build.cmake built on macOS or Linux, packs it with the ZIP packer
        // and installs the packed asset on Linux.
        if (argc == 5 && std::string_view(argv[1]) == "--package") {
            package_qnx_host(c, argv[2], std::filesystem::absolute(argv[3]),
                             std::filesystem::absolute(argv[4]));

            return 0;
        }

        if (argc == 4 && std::string_view(argv[1]) == "--check-asset") {
            const auto asset = std::filesystem::absolute(argv[3]);
            std::cout << "Installed " << asset.string() << " " << sha256_file(asset) << ": engine "
                      << check_qnx_host_asset(c, argv[2], asset) << '\n';

            return 0;
        }

        if (argc == 5 && std::string_view(argv[1]) == "--pack-installed") {
            std::cout << pack_installed(c, argv[2], qnx_host_prebuilt_pin(argv[2]),
                                        std::filesystem::absolute(argv[3]),
                                        std::filesystem::absolute(argv[4]))
                                 .dump()
                      << '\n';

            return 0;
        }

        check(c.at("schema") == 1 && c.at("windows_x64").at("version") == "11.1.0",
              "pinned component schema");

        for (const auto *role : {"qemu", "extractor"}) {
            const auto &p = c.at("windows_x64").at(role);
            check(p.at("url").get<std::string>().starts_with("https://") &&
                          p.at("sha256").get<std::string>().size() == 64,
                  "exact HTTPS/SHA pins");
        }

        const auto &mac = c.at("macos_arm64");
        check(mac.at("version") == "11.1.2" && mac.at("system_only_runtime") == true,
              "portable Mac recipe");

        for (const auto *role : {"source", "pkgconf"}) {
            check(mac.at(role).at("sha256").get<std::string>().size() == 64, "Mac source pins");
        }

        check(mac.at("dependencies").size() == 4 && mac.at("python_wheels").size() == 4 &&
                      mac.at("patched_sources").size() == 7,
              "complete pinned Mac build graph");
        // Every engine of the CMake recipe carries the RAM window device; only macOS adds HVF.
        const auto &linux_recipe = c.at("linux_x64");
        check(mac.at("patches") == Json::array({"src/app/qnx-host-ram-window.patch",
                                                "src/app/qnx-host.patch"}) &&
                      linux_recipe.at("patches") ==
                              Json::array({"src/app/qnx-host-ram-window.patch"}) &&
                      linux_recipe.at("patched_sources").contains("hw/misc/voyemu_ram_window.c") &&
                      linux_recipe.at("patched_sources").at("hw/misc/voyemu_ram_window.c") ==
                              mac.at("patched_sources").at("hw/misc/voyemu_ram_window.c"),
              "RAM window patch shared by the CMake recipes");
        // The host install fixture lives in the runner's private TMPDIR, never in the checkout.
        const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                          ("voyemu-qnx-host-" + random_token());
        ensure_private_directory(root);
        struct Cleanup {
            std::filesystem::path root;

            ~Cleanup() {
                std::filesystem::remove_all(root);
            }
        } cleanup{root};

        if (!os::host_windows) {
            posix_factory_version_transition(root / "version-transition", c);
        }

        pack_installed_tests(root);
        pack_windows_source_tests(root);
        bool failed = false;
        try {
            install_qnx_host(root, true, 0);
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed &&
                      !std::filesystem::exists(root /
                                               ".local/toolchains/qnx-host-windows-11.1.0") &&
                      os::FileLock(root / ".local/toolchains/qnx-host.lock", true).held(),
              "offline missing input cannot publish and lock released");
        const auto &win = c.at("windows_file_backend");
        check(win.at("version") == "11.1.2" && win.at("patched_sources").size() == 11 &&
                      win.at("dependencies").size() == 6,
              "complete Windows source recipe");
        check(win.at("verified_runtime").at("files").size() == 13 &&
                      win.at("verified_runtime").at("files").contains("licenses/qemu/COPYING") &&
                      win.at("verified_runtime").at("files").contains("licenses/glib2/COPYING") &&
                      win.at("verified_runtime")
                              .at("files")
                              .contains("licenses/libiconv/COPYING.LIB"),
              "Windows runtime retains dependency licenses");
        // The Windows engine comes only from its published asset, which the asset installer keeps
        // in the asset cache; a ZIP of the fixture runtime stands in for it.
        const auto payload = root / "windows-payload";
        ensure_private_directory(payload);
        Json fixture = win;
        fixture["verified_runtime"]["files"] = Json::object();

        for (const auto *name : {"qemu-system-aarch64.exe", "libglib-2.0-0.dll", "libintl-8.dll",
                                 "libiconv-2.dll", "libpcre2-8-0.dll", "zlib1.dll"}) {
            write_private_json(payload / name, Json{{"fixture", name}});
            fixture["verified_runtime"]["files"][name] = {
                    {"sha256", sha256_file(payload / name)},
                    {"bytes", std::filesystem::file_size(payload / name)}};
        }

        fixture["verified_runtime"]["qnx_file_backend"]["engine_sha256"] =
                sha256_file(payload / "qemu-system-aarch64.exe");
        const auto windows_asset = [&](const std::string &name) {
            const auto asset = root / (name + ".zip");
            write_qnx_host_asset(payload, asset, false, "windows-x64");
            const Json pin{{"url", "https://example.invalid/" + name + ".zip"},
                           {"sha256", sha256_file(asset)}};
            ensure_private_directory(pinned_asset_cache(root));
            std::filesystem::copy_file(asset, tool_file(root, pin.at("sha256").get<std::string>()));

            return pin;
        };
        const auto asset = windows_asset("windows");
        check(failure([&] {
                  install_cached_windows_qnx_host(root, fixture, 0, nullptr, true);
              }).starts_with("QNX_HOST:"),
              "Windows engine requires a published asset pin");
        const auto installed_windows = install_cached_windows_qnx_host(root, fixture, 0, asset,
                                                                       true);
        check(installed_windows.at("cached") == false &&
                      installed_windows.at("qnx_file_backend") ==
                              fixture.at("verified_runtime").at("qnx_file_backend"),
              "Windows engine asset installs capability");
        check(install_cached_windows_qnx_host(root, fixture, 0, asset, true).at("cached") == true,
              "Windows installed engine validates without reinstall");
        const std::filesystem::path installed_directory =
                installed_windows.at("directory").get<std::string>();
        const auto windows_engine =
                std::filesystem::path(installed_windows.at("executable").get<std::string>())
                        .parent_path();
        write_private_json(windows_engine / "zlib1.dll", Json{{"foreign", true}});
        check(!failure([&] {
                   install_cached_windows_qnx_host(root, fixture, 0, asset, true);
               }).empty(),
              "changed installed DLL rejected");
        std::filesystem::remove_all(installed_directory);
        std::filesystem::remove_all(windows_engine);
        write_private_json(payload / "foreign.dll", Json{{"foreign", true}});
        const auto foreign = windows_asset("foreign");
        check(!failure([&] {
                   install_cached_windows_qnx_host(root, fixture, 0, foreign, true);
               }).empty() &&
                      !std::filesystem::exists(installed_directory),
              "unselected runtime DLL of the asset rejected before publish");
        std::filesystem::remove(payload / "foreign.dll");
        install_cached_windows_qnx_host(root, fixture, 0, asset, true);
        const auto moved_install = root / "moved-install";
        std::filesystem::rename(installed_directory, moved_install);
        std::filesystem::create_directory_symlink(moved_install, installed_directory);
        check(!failure([&] {
                   install_cached_windows_qnx_host(root, fixture, 0, asset, true);
               }).empty(),
              "linked installed engine directory rejected");
        std::filesystem::remove(installed_directory);
        std::filesystem::remove_all(moved_install);
        auto wrong = fixture;
        wrong["verified_runtime"]["qnx_file_backend"]["engine_sha256"] = std::string(64, '0');
        check(!failure([&] {
                   install_cached_windows_qnx_host(root, wrong, 0, asset, true);
               }).empty(),
              "capability cannot name a different engine");
        // The engine version is recipe data: another version selects its own directory.
        auto upgraded = fixture;
        upgraded["version"] = "11.2.0";
        upgraded["verified_runtime"]["qnx_file_backend"]["version"] = "11.2.0";
        const auto installed_upgrade = install_cached_windows_qnx_host(root, upgraded, 0, asset,
                                                                       true);
        check(installed_upgrade.at("version") == "11.2.0" &&
                      std::filesystem::path(installed_upgrade.at("executable").get<std::string>())
                              .parent_path()
                              .filename()
                              .string()
                              .starts_with("qnx-engine-windows-11.2.0-"),
              "Windows engine version comes from its recipe");
        std::filesystem::remove_all(installed_upgrade.at("directory").get<std::string>());
        const auto windows_binding = [&](const std::filesystem::path &base) {
            Json value{{"schema", 1},
                       {"qnx_qemu", (base / "qemu-system-aarch64.exe").string()},
                       {"graphics", (base / "voyemu.exe").string()},
                       {"angle", (base / "gles_angle").string()},
                       {"pins", Json::array()},
                       {"qnx_file_backend", {{"schema", 1}, {"version", "11.1.2"}}}};
            const std::string engine_pin(64, '7'), angle = value.at("angle").get<std::string>();
            value["pins"].push_back(
                    {{"path", value.at("qnx_qemu").get<std::string>()}, {"sha256", engine_pin}});
            value["pins"].push_back({{"path", value.at("graphics").get<std::string>()},
                                     {"sha256", std::string(64, '8')}});
            value["pins"].push_back(
                    {{"path", (std::filesystem::path(angle) / "libEGL.dll").string()},
                     {"sha256", std::string(64, '9')}});
            value["pins"].push_back(
                    {{"path", (std::filesystem::path(angle) / "libGLESv2.dll").string()},
                     {"sha256", std::string(64, 'a')}});
            value["qnx_file_backend"]["engine_sha256"] = engine_pin;

            return value;
        };
        const auto binding = qnx_host_bindings_path(root);
        ensure_private_directory(binding.parent_path());
        check(binding.filename() == "installed.json" &&
                      binding == root / ".local/toolchains/installed.json",
              "single shared host binding file");

        const Json explicit_binding{{"schema", 1}, {"qnx_qemu", "explicit-user-engine"}};

        // Windows reads its section of the shared binding file.
        if (voyemu::os::host_windows) {
            const auto windows_section = windows_binding(root / "windows-toolchains");
            const Json flat{{"schema", 1},
                            {"qnx_qemu", "macos-engine"},
                            {"graphics", "macos-self"},
                            {"angle", "macos-angle"},
                            {"pins", Json::array()},
                            {"factory",
                             {{"kind", "voyemu-macos-qnx-host"},
                              {"component_sha256", std::string(64, '0')},
                              {"engine_receipt_sha256", std::string(64, '0')}}}};
            write_private_json(binding, flat);
            bool refused = false;
            try {
                ensure_qnx_host_bindings(root, true);
            } catch (...) {
                refused = true;
            }

            check(refused && read_private_json(binding) == flat,
                  "flat shared binding without a Windows section is refused");
            const Json unmanaged{{"schema", 1}, {"windows", windows_section}};
            write_private_json(binding, unmanaged);
            const auto epoch = cache_file_identity(binding);
            check(!failure([&] {
                       ensure_qnx_host_bindings(root, true);
                   }).empty() &&
                          !failure([&] {
                               qnx_host_binding_view(root, unmanaged);
                           }).empty() &&
                          !failure([&] {
                               qnx_host_binding_view(root, flat);
                           }).empty() &&
                          read_private_json(binding) == unmanaged &&
                          cache_file_identity(binding) == epoch,
                  "unproven Windows bindings stay unchanged; no flat fallback");
        } else {
            write_private_json(binding, explicit_binding);
            check(ensure_qnx_host_bindings(root, true) == explicit_binding &&
                          read_private_json(binding) == explicit_binding,
                  "explicit host bindings preserved without installation");
            {
                const Json shared_with_windows{{"schema", 1}, {"windows", {{"schema", 1}}}};
                check(qnx_host_binding_view(root, shared_with_windows) == shared_with_windows,
                      "non-Windows binding view stays the flat document");
            }
        }

        // The engine of each host: the extracted Windows runtime, the macOS and the Linux build
        // recipes.
        if (os::host_windows) {
            if (argc == 3 && std::string(argv[1]) == "--extract") {
                extract_qnx_unpacker(std::filesystem::canonical(argv[2]), root / "unpacker");
                check(std::filesystem::file_size(root / "unpacker/7z.exe") == 575488 &&
                              std::filesystem::file_size(root / "unpacker/7z.dll") == 1906176,
                      "exact ready extractor payload");
                ProcessSpec spec;
                spec.executable = root / "unpacker/7z.exe";
                spec.arguments = {"i"};
                spec.directory = root;
                spec.output = root / "probe.log";
                const auto result = execute(spec, 15000);
                check(result.exit_code == 0 && result.output.find("Nsis") != std::string::npos,
                      "ready extractor supports QEMU archive");
                bool duplicate = false;
                try {
                    extract_qnx_unpacker(std::filesystem::canonical(argv[2]), root / "unpacker");
                } catch (...) {
                    duplicate = true;
                }

                check(duplicate, "cannot overwrite extractor output");
            }

            if (argc == 3 && std::string(argv[1]) == "--install") {
                const auto actual = std::filesystem::canonical(argv[2]);
                const auto installed = install_qnx_host(actual, true, 0);
                check(installed.at("ready") == true, "offline retained package install");
                check(install_qnx_host(actual, true, 0).at("cached") == true,
                      "installed tree reverified");
                std::cout << installed.dump() << '\n';
            }
        } else if (os::platform_name == "macOS") {
            const auto diagnostics_stage = root / "diagnostic-source",
                       diagnostics_logs = root / "diagnostic-logs";
            ensure_private_directory(diagnostics_stage / "build/meson-logs");
            write_private_json(diagnostics_stage / "17.log", Json{{"phase", "configure"}});
            write_private_json(diagnostics_stage / "build/config.log",
                               Json{{"failure", "offline pip configure failure"}});
            write_private_json(diagnostics_stage / "build/meson-logs/meson-log.txt",
                               Json{{"phase", "meson"}});
            bool original_preserved = false;
            try {
                QnxHostBuildStage stage(diagnostics_stage, diagnostics_logs);
                throw std::runtime_error("original configure failure");
            } catch (const std::exception &error) {
                original_preserved = std::string(error.what()) == "original configure failure";
            }

            check(original_preserved && !std::filesystem::exists(diagnostics_stage) &&
                          read_private_json(diagnostics_logs / "configure.log").at("failure") ==
                                  "offline pip configure failure" &&
                          read_private_json(diagnostics_logs / "17.log").at("phase") ==
                                  "configure" &&
                          read_private_json(diagnostics_logs / "meson-log.txt").at("phase") ==
                                  "meson",
                  "nested diagnostics survive failure without masking original or leaking stage");
            const auto rejected_logs = root / "diagnostic-logs-file",
                       failed_stage = root / "diagnostic-cleanup-source";
            write_private_json(rejected_logs, Json{{"ordinary", true}});
            ensure_private_directory(failed_stage);
            original_preserved = false;
            try {
                QnxHostBuildStage stage(failed_stage, rejected_logs);
                throw std::runtime_error("original configure failure");
            } catch (const std::exception &error) {
                original_preserved = std::string(error.what()) == "original configure failure";
            }

            check(original_preserved && !std::filesystem::exists(failed_stage) &&
                          read_private_json(rejected_logs).at("ordinary") == true,
                  "diagnostic destination failure cannot mask original or prevent source cleanup");
            const auto bounded_stage = root / "diagnostic-bounded-source",
                       bounded_logs = root / "diagnostic-bounded-logs";
            ensure_private_directory(bounded_stage / "build");
            {
                std::ofstream large(bounded_stage / "build/config.log", std::ios::binary);
                large.seekp(5ULL << 20);
                large.put('Z');
            }
            { QnxHostBuildStage stage(bounded_stage, bounded_logs); }
            check(!std::filesystem::exists(bounded_stage) &&
                          std::filesystem::file_size(bounded_logs / "configure.log") <=
                                  (4ULL << 20),
                  "retained nested log has finite per-file bound");
            const auto linked_stage = root / "diagnostic-linked-source",
                       linked_logs = root / "diagnostic-linked-logs",
                       external = root / "diagnostic-external";
            ensure_private_directory(linked_stage / "build");
            write_private_json(external, Json{{"private", true}});
            std::filesystem::create_symlink(external, linked_stage / "build/config.log");
            { QnxHostBuildStage stage(linked_stage, linked_logs); }
            check(!std::filesystem::exists(linked_stage) &&
                          !std::filesystem::exists(linked_logs / "configure.log") &&
                          read_private_json(external).at("private") == true,
                  "nested symlink cannot copy or remove external diagnostic");
            const auto component_pin = qnx_host_recipe_identity(mac);
            const auto legacy = root / ".local/toolchains/qnx-host-macos-11.1.2";
            const auto fixture_pin = fixture_asset(root, mac);
            const auto plan = qnx_host_files(root, mac, "macos",
                                             fixture_pin.at("sha256").get<std::string>());
            const auto current = plan.record;
            ensure_private_directory(legacy);
            const Json old_receipt{{"component_sha256", "old-recipe"},
                                   {"executable_sha256", "old-binary"}};
            write_private_json(legacy / "qnx-host.json", old_receipt);
            write_private_json(legacy / "qemu-system-aarch64", Json{{"legacy", true}});
            const auto old_binary_pin = sha256_file(legacy / "qemu-system-aarch64");
            failed = false;
            try {
                install_qnx_host(root, true, 0);
            } catch (const std::exception &) {
                failed = true;
            }

            check(failed && !std::filesystem::exists(current) &&
                          read_private_json(legacy / "qnx-host.json") == old_receipt &&
                          sha256_file(legacy / "qemu-system-aarch64") == old_binary_pin,
                  "new recipe cannot overwrite legacy installation");
            install_prebuilt_qnx_host(root, mac, fixture_pin, "macos", true, 0);
            auto colliding_pin = component_pin;
            colliding_pin.back() = colliding_pin.back() == '0' ? '1' : '0';
            auto bad_receipt = plan.receipt;
            bad_receipt["component_sha256"] = colliding_pin;
            write_private_json(current / "qnx-host.json", bad_receipt);
            check(!failure([&] {
                       install_prebuilt_qnx_host(root, mac, fixture_pin, "macos", true, 0);
                   }).empty(),
                  "matching path prefix cannot bypass full recipe SHA");
            write_private_json(current / "qnx-host.json", plan.receipt);
            const auto installed_fixture = install_prebuilt_qnx_host(root, mac, fixture_pin,
                                                                     "macos", true, 0);
            check(installed_fixture.at("cached") == true &&
                          installed_fixture.at("directory") == current.string() &&
                          current != legacy,
                  "new recipe uses distinct validated cache path");
            check(read_private_json(legacy / "qnx-host.json") == old_receipt &&
                          sha256_file(legacy / "qemu-system-aarch64") == old_binary_pin,
                  "new recipe cache preserves old receipt and executable");

            // A factory binding names the current engine and self; explicit user bindings remain
            // untouched.
            const auto program = root / "voyemu",
                       angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
            ensure_private_directory(angle);
            write_private_json(program, Json{{"current-self", true}});
            write_private_json(angle / "libEGL.dylib", Json{{"EGL", true}});
            write_private_json(angle / "libGLESv2.dylib", Json{{"GLES", true}});
            std::filesystem::remove(binding);
            const auto created = fixture_factory(root, fixture_pin);
            check(created.at("qnx_qemu") == (plan.engine / plan.binary).string() &&
                          created.contains("factory") &&
                          created.at("pins").at(1).at("sha256") == sha256_file(program),
                  "managed factory did not name engine/current self");
            const auto created_identity = cache_file_identity(binding);
            check(fixture_factory(root, fixture_pin) == created &&
                          cache_file_identity(binding) == created_identity,
                  "current managed factory unexpectedly rewritten");
            const auto binding_pin = sha256_file(binding);
            write_private_json(program, Json{{"new-current-self", true}});
            const auto self_refreshed = fixture_factory(root, fixture_pin);
            check(self_refreshed.at("qnx_qemu") == created.at("qnx_qemu") &&
                          self_refreshed.at("pins").at(1).at("sha256") == sha256_file(program) &&
                          self_refreshed.at("pins").at(0) == created.at("pins").at(0),
                  "managed self refresh changed engine");
            check(sha256_file(binding.parent_path() /
                              ("portable-host-" + binding_pin + ".previous.json")) == binding_pin,
                  "managed self refresh snapshot failed");
            auto rejects_managed = [&](Json value) {
                write_private_json(binding, value);
                const auto before = sha256_file(binding);
                bool rejected = false;
                try {
                    fixture_factory(root, fixture_pin);
                } catch (...) {
                    rejected = true;
                }

                check(rejected && sha256_file(binding) == before,
                      "invalid managed binding was installed");
            };

            // Stale markers and digests are refreshed; a binding of another shape is rejected.
            for (const auto &[field, index] :
                 {std::pair{"component_sha256", -1}, std::pair{"engine_receipt_sha256", -1},
                  std::pair{"sha256", 0}, std::pair{"sha256", 3}}) {
                auto stale = self_refreshed;
                (index < 0 ? stale["factory"] : stale["pins"][index])[field] = std::string(64, '0');
                write_private_json(binding, stale);
                const auto stale_pin = sha256_file(binding);
                check(fixture_factory(root, fixture_pin) == self_refreshed &&
                              read_private_json(binding) == self_refreshed &&
                              sha256_file(binding.parent_path() / ("portable-host-" + stale_pin +
                                                                   ".previous.json")) == stale_pin,
                      "stale managed binding was not refreshed");
            }

            auto malformed = self_refreshed;
            malformed["pins"][3] = malformed["pins"][2];
            rejects_managed(malformed);
            malformed = self_refreshed;
            malformed["factory"]["kind"] = "voyemu-other-qnx-host";
            rejects_managed(malformed);
            malformed = self_refreshed;
            malformed["pins"][1]["sha256"] = "not-a-digest";
            rejects_managed(malformed);
            const auto lockfile = binding.string() + ".factory.lock";
            auto held = std::make_unique<os::FileLock>(lockfile, true);
            check(held->held(), "fixture factory lock");
            bool locked = false;
            try {
                fixture_factory(root, fixture_pin);
            } catch (const std::exception &error) {
                locked = std::string(error.what()).find("already in preparation") !=
                         std::string::npos;
            }

            held.reset();
            check(locked, "concurrent factory publication was not rejected");
            std::string mutable_record = "old", foreign_record = "foreign";
            unsigned writes = 0;
            bool foreign_rejected = false;
            try {
                publish_host_refresh(
                        std::array<HostRefreshRecord, 3>{{{binding, "old", "ours"}, {}, {}}},
                        [&](const auto &) {
                            return mutable_record;
                        },
                        [&](const auto &, const auto &bytes) {
                            ++writes;
                            mutable_record = bytes;
                        },
                        [&] {
                            mutable_record = foreign_record;
                        });
            } catch (...) {
                foreign_rejected = true;
            }

            check(foreign_rejected && mutable_record == foreign_record && writes == 0,
                  "foreign binding replaced during recognition/publication was overwritten");

            // One shared file carries the macOS factory keys and the Windows binding section; a
            // macOS refresh keeps the section.
            const auto windows_section = windows_binding(root / "windows-toolchains");
            auto unified = self_refreshed;
            unified["windows"] = windows_section;
            write_private_json(binding, unified);
            const auto unified_bytes = read_private_json(binding);
            check(fixture_factory(root, fixture_pin) == unified &&
                          read_private_json(binding) == unified_bytes,
                  "macOS refresh changed the shared Windows section");
            // A Windows section is read on macOS too; its path spelling is not a native POSIX path.
            const auto foreign_windows = Json{
                    {"schema", 1},
                    {"qnx_qemu", R"(Z:\Users\owner\voyemu\qemu-system-aarch64.exe)"},
                    {"graphics", R"(Z:\Users\owner\voyemu\voyemu.exe)"},
                    {"angle", R"(Z:\Users\owner\voyemu\gles_angle)"},
                    {"pins",
                     Json::array({{{"path", R"(Z:\Users\owner\voyemu\qemu-system-aarch64.exe)"},
                                   {"sha256", std::string(64, '7')}},
                                  {{"path", R"(Z:\Users\owner\voyemu\voyemu.exe)"},
                                   {"sha256", std::string(64, '8')}},
                                  {{"path", R"(Z:\Users\owner\voyemu\gles_angle\libEGL.dll)"},
                                   {"sha256", std::string(64, '9')}},
                                  {{"path", R"(Z:\Users\owner\voyemu\gles_angle\libGLESv2.dll)"},
                                   {"sha256", std::string(64, 'a')}}})},
                    {"qnx_file_backend",
                     {{"schema", 1},
                      {"version", "11.1.2"},
                      {"engine_sha256", std::string(64, '7')}}}};

            for (unsigned mode = 0; mode < 2; ++mode) {
                auto section = foreign_windows;

                if (mode == 1) {
                    section["qnx_qemu"] = "Z:/Users/owner/voyemu/qemu-system-aarch64.exe";
                    section["pins"][0]["path"] = section.at("qnx_qemu");
                }

                auto shared = self_refreshed;
                shared["windows"] = section;
                write_private_json(binding, shared);
                const auto joined = fixture_factory(root, fixture_pin);
                check(joined.at("windows") == section,
                      "foreign Windows paths lost their exact spelling");
                const auto joined_identity = cache_file_identity(binding);
                check(fixture_factory(root, fixture_pin) == joined &&
                              cache_file_identity(binding) == joined_identity,
                      "foreign Windows section refresh is not idempotent");
            }

            auto rejects_windows = [&](Json value) {
                auto shared = self_refreshed;
                shared["windows"] = value;
                write_private_json(binding, shared);
                const auto before = sha256_file(binding);
                bool rejected = false;
                try {
                    fixture_factory(root, fixture_pin);
                } catch (...) {
                    rejected = true;
                }

                check(rejected && sha256_file(binding) == before,
                      "invalid Windows binding section was installed");
            };
            {
                auto value = foreign_windows;
                value["qnx_qemu"] = R"(Z:\Users\owner\voyemu\qemu-system-aarch64.exe.bak)";
                value["pins"][0]["path"] = value.at("qnx_qemu");
                rejects_windows(value);
            }
            {
                auto value = foreign_windows;
                value["pins"][2]["path"] = R"(Z:\Users\owner\voyemu\foreign\libEGL.dll)";
                rejects_windows(value);
            }
            {
                auto value = foreign_windows;
                value["pins"][3] = value["pins"][2];
                rejects_windows(value);
            }
            {
                auto value = foreign_windows;
                value["pins"][3] = value["pins"][2];
                value["pins"][3]["path"] = "Z:/Users/owner/voyemu/gles_angle/libEGL.dll";
                rejects_windows(value);
            }
            {
                auto value = foreign_windows;
                value["qnx_file_backend"]["engine_sha256"] = std::string(64, '0');
                rejects_windows(value);
            }
            {
                auto value = windows_section;
                value["schema"] = 2;
                rejects_windows(value);
            }
            {
                auto value = windows_section;
                value["angle"] = program.string();
                rejects_windows(value);
            }
            {
                auto value = windows_section;
                value["qnx_file_backend"]["engine_sha256"] = std::string(64, '0');
                rejects_windows(value);
            }

            // install_native_dependencies of a newer pinned Emulator rewrites the installed ANGLE
            // libraries after an earlier release pinned them: the refresh must take the pins of the
            // installed libraries, which the QNX package acceptance rechecks.
            write_private_json(binding, self_refreshed);
            const auto pinned_egl = sha256_file(angle / "libEGL.dylib"),
                       pinned_gles = sha256_file(angle / "libGLESv2.dylib");
            write_private_json(angle / "libEGL.dylib", Json{{"installed", "later emulator"}});
            write_private_json(angle / "libGLESv2.dylib", Json{{"installed", "later emulator"}});
            const auto installed_libraries = fixture_factory(root, fixture_pin);
            check(installed_libraries.at("pins").at(2).at("sha256") ==
                                  sha256_file(angle / "libEGL.dylib") &&
                          installed_libraries.at("pins").at(3).at("sha256") ==
                                  sha256_file(angle / "libGLESv2.dylib") &&
                          installed_libraries.at("pins").at(2).at("sha256") != pinned_egl &&
                          installed_libraries.at("pins").at(3).at("sha256") != pinned_gles &&
                          installed_libraries.at("qnx_qemu") == self_refreshed.at("qnx_qemu") &&
                          installed_libraries.at("pins").at(0) == self_refreshed.at("pins").at(0) &&
                          read_private_json(binding) == installed_libraries,
                  "installed ANGLE replacement retained the earlier library pins");

            write_private_json(binding, explicit_binding);
            const auto custom_identity = cache_file_identity(binding);
            check(fixture_factory(root, fixture_pin) == explicit_binding &&
                          cache_file_identity(binding) == custom_identity,
                  "explicit custom binding was refreshed");

            if (argc == 3 && std::string(argv[1]) == "--install") {
                const auto actual = std::filesystem::canonical(argv[2]);
                const auto installed = install_qnx_host(actual, false);
                check(installed.at("ready") == true, "Mac pinned engine install");
                check(install_qnx_host(actual, true).at("cached") == true,
                      "Mac receipt reverified offline");
                std::cout << installed.dump() << '\n';
            }
        } else {
            const auto &linux_recipe = c.at("linux_x64");
            check(linux_recipe.at("version") == "11.1.2" &&
                          linux_recipe.at("source") == mac.at("source") &&
                          linux_recipe.at("dependencies").size() == 5 &&
                          linux_recipe.at("python_wheels") == mac.at("python_wheels") &&
                          linux_recipe.at("compiler").at("target") == "x86_64-linux-gnu.2.34",
                  "complete pinned Linux build graph");
            // The engine links only the system C library of the glibc baseline.
            const auto needed = qnx_host_elf_needed(std::filesystem::canonical("/proc/self/exe"));
            check(std::find(needed.begin(), needed.end(), "libc.so.6") != needed.end(),
                  "ELF dependencies of a dynamic executable");
            const auto fixture_pin = fixture_asset(root, linux_recipe);
            const auto plan = qnx_host_files(root, linux_recipe, "linux",
                                             fixture_pin.at("sha256").get<std::string>());
            const auto engine_directory = plan.engine;
            install_prebuilt_qnx_host(root, linux_recipe, fixture_pin, "linux", true, 0);
            auto invalid = plan.receipt;
            invalid["component_sha256"] = std::string(64, '0');
            write_private_json(plan.record / "qnx-host.json", invalid);
            check(!failure([&] {
                       install_prebuilt_qnx_host(root, linux_recipe, fixture_pin, "linux", true, 0);
                   }).empty(),
                  "installed Linux engine of another recipe accepted");
            write_private_json(plan.record / "qnx-host.json", plan.receipt);
            const auto linux_installed = install_prebuilt_qnx_host(root, linux_recipe, fixture_pin,
                                                                   "linux", true, 0);
            check(linux_installed.at("cached") == true &&
                          linux_installed.at("executable") ==
                                  (engine_directory / "qemu-system-aarch64").string(),
                  "installed Linux engine reverified offline");
            // A fresh shared binding file gets the factory binding of the Linux engine and ANGLE.
            const auto program = root / "voyemu",
                       angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
            ensure_private_directory(angle);
            write_private_json(program, Json{{"self", true}});
            write_private_json(angle / "libEGL.so", Json{{"EGL", true}});
            write_private_json(angle / "libGLESv2.so", Json{{"GLES", true}});
            std::filesystem::remove(binding);
            const auto factory = fixture_factory(root, fixture_pin);
            check(factory.at("qnx_qemu") == (engine_directory / "qemu-system-aarch64").string() &&
                          factory.at("angle") == angle.string() &&
                          factory.at("factory").at("kind") == "voyemu-linux-qnx-host" &&
                          factory.at("pins").size() == 4 &&
                          factory.at("pins").at(2).at("path") == (angle / "libEGL.so").string() &&
                          read_private_json(binding) == factory,
                  "Linux factory binding");
            const auto factory_identity = cache_file_identity(binding);
            check(fixture_factory(root, fixture_pin) == factory &&
                          cache_file_identity(binding) == factory_identity,
                  "current Linux factory binding rewritten");
            write_private_json(program, Json{{"new-self", true}});
            const auto refreshed = fixture_factory(root, fixture_pin);
            check(refreshed.at("pins").at(1).at("sha256") == sha256_file(program) &&
                          refreshed.at("pins").at(0) == factory.at("pins").at(0),
                  "Linux factory self refresh");
            // An ANGLE digest of an earlier emulator is replaced from the installed libraries.
            auto stale = refreshed;
            stale["pins"][2]["sha256"] = std::string(64, '0');
            write_private_json(binding, stale);
            const auto stale_pin = sha256_file(binding);
            check(fixture_factory(root, fixture_pin) == refreshed &&
                          read_private_json(binding) == refreshed &&
                          sha256_file(binding.parent_path() / ("portable-host-" + stale_pin +
                                                               ".previous.json")) == stale_pin,
                  "stale Linux ANGLE pin not refreshed");

            // The installed engine boots an AArch64 guest with the machine, translation, clock and
            // shared RAM file of the QNX launch: the guest writes a line to the PL011 UART and
            // powers off through PSCI.
            if (argc == 3 && std::string(argv[1]) == "--boot") {
                const auto actual = std::filesystem::canonical(argv[2]);
                Json engine;
                try {
                    engine = install_qnx_host(actual, true, 0);
                } catch (const std::exception &error) {
                    std::cerr << "Installed QNX engine required: " << error.what() << '\n';

                    return 77;
                }

                // movz x1, #0x0900, lsl #16; adr x2, message; 1: ldrb w3, [x2], #1; cbz w3, 2f;
                // strb w3, [x1]; b 1b; 2: movz x0, #8; movk x0, #0x8400, lsl #16; smc #0; hvc #0;
                // 3: wfi; b 3b; message: "VOYEMU QNX ENGINE BOOT\n"
                const std::array<std::uint32_t, 20> guest{
                        0xd2a12001, 0x10000162, 0x38401443, 0x34000063, 0x39000023,
                        0x17fffffd, 0xd2800100, 0xf2b08000, 0xd4000003, 0xd4000002,
                        0xd503207f, 0x17ffffff, 0x45594f56, 0x5120554d, 0x4520584e,
                        0x4e49474e, 0x4f422045, 0x000a544f, 0x00000000, 0x00000000};
                const auto session = root / "boot";
                ensure_private_directory(session);
                {
                    std::ofstream image(session / "guest.bin", std::ios::binary);
                    image.write(reinterpret_cast<const char *>(guest.data()),
                                static_cast<std::streamsize>(guest.size() * sizeof(std::uint32_t)));
                }
                // The QMP socket lives in the runtime directory of a session launch, not under the
                // project root, whose length is unbounded and exceeds sun_path in a deep checkout.
                const auto qmp = native_socket_root() / (random_token() + "-qmp.sock");
                const auto launch = qnx_ram_launch(host_qnx_engine);
                ProcessSpec spec;
                spec.executable = engine.at("executable").get<std::string>();
                spec.arguments = {"-machine",
                                  launch.machine,
                                  "-accel",
                                  launch.accelerator,
                                  "-cpu",
                                  qnx_engine_cpu(host_qnx_engine),
                                  "-m",
                                  "8192",
                                  "-smp",
                                  "8",
                                  "-nodefaults",
                                  "-display",
                                  "none",
                                  "-qmp",
                                  "unix:" + qmp.string() + ",server=on,wait=off",
                                  "-nic",
                                  "none",
                                  "-no-reboot",
                                  "-kernel",
                                  (session / "guest.bin").string(),
                                  "-serial",
                                  "file:" + (session / "serial.log").string()};

                for (auto option : launch.options) {
                    const auto at = option.find("${SESSION}");

                    if (at != std::string::npos) {
                        option.replace(at, 10, session.string());
                    }

                    spec.arguments.push_back(option);
                }

                spec.directory = session;
                spec.output = session / "engine.log";
                const auto result = execute(spec, 60000);
                std::filesystem::remove(qmp);
                std::ifstream serial(session / "serial.log");
                const std::string line((std::istreambuf_iterator<char>(serial)),
                                       std::istreambuf_iterator<char>());
                check(!result.timed_out && result.exit_code == 0 &&
                              line == "VOYEMU QNX ENGINE BOOT\n" &&
                              std::filesystem::file_size(session / "qnx-ram.bin") == 8ULL << 30,
                      "installed engine boots the guest with the QNX launch");
                std::cout << "QNX engine booted the AArch64 guest: " << engine.at("executable")
                          << '\n';
            }
        }

        if (argc == 3 && std::string(argv[1]) == "--install-windows-cached") {
            const auto actual = std::filesystem::canonical(argv[2]);
            const auto prebuilt = qnx_host_prebuilt_pin("windows_file_backend");
            const auto installed = install_cached_windows_qnx_host(actual, win, 0, prebuilt, false);
            check(installed.at("ready") == true &&
                          installed.at("qnx_file_backend") ==
                                  win.at("verified_runtime").at("qnx_file_backend"),
                  "actual pinned Windows runtime installed");
            check(install_cached_windows_qnx_host(actual, win, 0, prebuilt, true).at("cached") ==
                          true,
                  "actual pinned Windows runtime offline reuse");
            std::cout << installed.dump() << '\n';
        }

        std::cout << "QNX host pins and installation guards passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

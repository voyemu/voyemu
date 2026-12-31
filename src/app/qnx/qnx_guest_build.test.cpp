#include "qnx_guest_build.hpp"
#include "error.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "qnx_imagefs.hpp"
#include "qnx_link_interface.hpp"
#include "qnx_lzo.hpp"
#include "qnx_passion.hpp"
#include "qnx_prepare.hpp"
#include "scratch_directory.hpp"
#include "toolchain_manifest.hpp"
#include <fstream>
#include <functional>
#include <iostream>
#include <regex>
#include <set>
using namespace voyemu;
namespace {
void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string failure(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
}

std::string failure_code(const std::function<void()> &call) {
    return std::string(message_code(failure(call)));
}

std::string read(const std::filesystem::path &file) {
    std::ifstream in(file, std::ios::binary);

    check(bool(in), "test input open");

    return std::string((std::istreambuf_iterator<char>(in)), {});
}

void write(const std::filesystem::path &file, std::string_view bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);

    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    check(bool(out), "test output write");
}

std::uint32_t word(std::string_view bytes, std::size_t at) {
    std::uint32_t n = 0;

    for (unsigned i = 0; i < 4; ++i) {
        n |= std::uint32_t(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
    }

    return n;
}

std::filesystem::path pinned_zig(const std::filesystem::path &root) {
    const std::string host(voyemu::os::build_tools_host),
            binary = "zig" + std::string(voyemu::os::executable_suffix);

    return root /
           embedded_toolchain_manifest()
                   .at("developerTools")
                   .at(host)
                   .at("zig")
                   .at("directory")
                   .get<std::string>() /
           binary;
}

// Check the linked observer, not just the feature flag or the shared setting-ready export.
void check_hmi_observer(std::string_view module, bool enabled) {
    const auto imports = qnx_link_imports(module);

    check(imports.strong.contains("clock_gettime") == enabled &&
                  imports.strong.contains("munlock") == enabled &&
                  (module.find("QIVI %llx %llu %llu\n") != std::string_view::npos) == enabled &&
                  (module.find("QGFX_IVICAST") != std::string_view::npos) == enabled,
          "observer HMI producer differs from platform");
}

// Builds the recipe of the adapter into output as <modules>-<file>. An adapter that shares the
// module set of an earlier one must build the same bytes.
void emit_recipe(const std::filesystem::path &root, const std::filesystem::path &output,
                 QnxGuestAdapter adapter, const Json &initial, bool offline,
                 const std::filesystem::path &headers = {}) {
    const auto name = qnx_guest_modules_name(adapter);
    const auto modules = output / ("." + qnx_guest_adapter_name(adapter));
    const auto receipt = build_qnx_guest_recipe(root, pinned_zig(root), modules, offline, adapter,
                                                initial, headers);

    check(!receipt.contains("source_inputs"),
          "guest recipe receipt must not pin repository sources");

    for (const auto &file : qnx_guest_module_files(adapter)) {
        if (file == "observer.so") {
            check_hmi_observer(read(modules / file),
                               qnx_adapter(adapter).platform == QnxGuestPlatform::qinggan11);
        }

        const auto asset = output / (name + "-" + file);

        if (std::filesystem::exists(asset)) {
            check(sha256_file(modules / file) == sha256_file(asset),
                  "adapters of one module set build different bytes");
            std::filesystem::remove(modules / file);
        } else {
            std::filesystem::rename(modules / file, asset);
        }
    }

    std::filesystem::remove(modules);
    std::cout << receipt.dump() << '\n';
}

// Links an OEM-like library with a GNU hash table that exports names, with the pinned Zig.
std::string library(const std::filesystem::path &zig, const std::filesystem::path &work,
                    const std::string &soname, const std::set<std::string> &names) {
    std::string assembly = ".text\n";

    for (const auto &name : names) {
        assembly += ".globl " + name + "\n.type " + name + ", %function\n" + name + ":\n ret\n";
    }

    write(work / (soname + ".s"), assembly);

    for (const std::vector<std::string> &args :
         {std::vector<std::string>{"clang", "-target", "aarch64-unknown-qnx7.0.0", "-c",
                                   (work / (soname + ".s")).string(), "-o",
                                   (work / (soname + ".o")).string()},
          std::vector<std::string>{"ld.lld", "-shared", "-nostdlib", "--hash-style=gnu", "-soname",
                                   soname, (work / (soname + ".o")).string(), "-o",
                                   (work / soname).string()}}) {
        ProcessSpec command;
        command.executable = zig;
        command.arguments = args;
        command.directory = work;
        const auto result = execute(command, 120000, 1 << 20);
        check(!result.timed_out && result.exit_code == 0, "OEM-like library link");
    }

    return read(work / soname);
}
} // namespace

int main(int argc, char **argv) {
    try {
        const auto passion_guest_floor = qnx_passion_source_reserve +
                                         qnx_passion_source_generated_cap;

        if (qnx_passion_guest_space_available(passion_guest_floor - 1) ||
            !qnx_passion_guest_space_available(passion_guest_floor) ||
            !qnx_passion_guest_space_available(passion_guest_floor + 1)) {
            throw std::runtime_error("Passion guest workspace inclusive disk floor");
        }

        const auto project = std::filesystem::canonical(__FILE__)
                                     .parent_path()
                                     .parent_path()
                                     .parent_path()
                                     .parent_path();
        const auto guest_source =
                std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
                "guest/qnx";
        const auto source_manifest = read_private_json(guest_source / "component.json");
        std::set<std::string> staged;

        for (const auto &name : source_manifest.at("sources")) {
            staged.insert(name.get<std::string>());
        }

        for (const auto *name : {"native_mcu_qinggan11_entry.c", "native_mcu_qinggan11.c",
                                 "native_mcu_qinggan11.h", "native_mcu_qinggan11.json"}) {
            staged.insert(name);
        }

        const std::regex local_include(R"inc(#include\s*"([^"/]+)")inc");

        for (const auto &name : staged) {
            std::ifstream in(guest_source / name);
            const std::string text((std::istreambuf_iterator<char>(in)), {});

            for (std::sregex_iterator at(text.begin(), text.end(), local_include), end; at != end;
                 ++at) {
                const auto header = (*at)[1].str();

                if (std::filesystem::is_regular_file(guest_source / header) &&
                    !staged.contains(header)) {
                    throw std::runtime_error("unstaged QNX guest dependency: " + name + " -> " +
                                             header);
                }
            }
        }

        // CI builds the module set of every adapter into one flat release directory. The explicit
        // offline recipe of one adapter builds candidates before they have pins.
        const bool local_recipe = argc == 6 && std::string_view(argv[1]) == "--recipe-adapter";

        const bool mounted = argc == 5 && std::string_view(argv[1]) == "--mounted-recipe";

        if (local_recipe || mounted || (argc == 4 && std::string_view(argv[1]) == "--recipe")) {
            const auto root = std::filesystem::canonical(argv[2]),
                       output = std::filesystem::absolute(argv[3]);

            if (local_recipe) {
                const auto adapter = qnx_adapter(argv[4]).adapter;
                const auto initial = Json::parse(argv[5]);
                const auto build = root / ".local/work";
                const auto relative = output.lexically_relative(build);
                check(output.lexically_normal() == output && !relative.empty() && relative != "." &&
                              *relative.begin() != "..",
                      "local recipe output must be below the project's .local/work");
                ensure_private_directory(output);
                emit_recipe(root, output, adapter, initial, true);
            } else {
                const auto headers = mounted ? std::filesystem::path(argv[4])
                                             : std::filesystem::path{};
                check(!mounted || (output == root / ".local/work/qnx-guest/asset" &&
                                   headers == root / ".local/toolchains/downloads/sources"),
                      "wrong private recipe inputs");
                ensure_private_directory(output);

                for (const auto &spec : qnx_adapter_registry) {
                    emit_recipe(root, output, spec.adapter,
                                qnx_guest_module_pins(spec.adapter).at("initialNativeState"),
                                mounted, headers);
                }
            }

            return 0;
        }

        // --run ROOT PROFILE OUTPUT reads the fetched originals of PROFILE and builds the modules
        // of the hardware adapter its profile-qnx.json names.
        // --verify-adapter ROOT PROFILE MODULES KIT reads the built modules of MODULES against the
        // pins of the hardware adapter and against the originals of the read-only KIT, without
        // installing the modules or requiring a second copy of the images in the checkout.
        // --verify-theme-setters-adapter takes the same arguments but a distinct recipe.
        const bool theme = argc == 6 &&
                           std::string_view(argv[1]) == "--verify-theme-setters-adapter";
        const bool verify = theme || (argc == 6 && std::string_view(argv[1]) == "--verify-adapter");

        if (verify || (argc == 5 && std::string_view(argv[1]) == "--run")) {
            const auto root = std::filesystem::canonical(argv[2]),
                       inputs = verify ? std::filesystem::canonical(argv[5])
                                       : root / ".local/profiles" / argv[3] / "qnx";
            const auto definition =
                    read_private_json(root / "profiles" / argv[3] / "profile-qnx.json", 128 * 1024);
            const auto &spec = qnx_adapter(definition.at("hardware_adapter").get<std::string>());
            const bool qinggan11 = spec.platform == QnxGuestPlatform::qinggan11,
                       passion = spec.platform == QnxGuestPlatform::passion;
            auto read = [](const std::filesystem::path &file) {
                std::ifstream in(file, std::ios::binary);

                if (!in) {
                    throw std::runtime_error("OEM input open");
                }

                return std::string((std::istreambuf_iterator<char>(in)), {});
            };
            const auto hyp = read(inputs / (passion ? "mifs_hyp_la.img" : "hyp_la.img")),
                       ifs = read(inputs / "ifs2_la.img");

            if (sha256_bytes(hyp) != spec.hyp_sha256 ||
                sha256_bytes(ifs) != definition.at("originals")
                                             .at("ifs2_la.img")
                                             .at("sha256")
                                             .get<std::string>()) {
                throw std::runtime_error("OEM pins");
            }

            std::uint32_t end = 0;

            for (unsigned i = 0; i < 4; ++i) {
                end |= std::uint32_t(static_cast<unsigned char>(hyp.at(0x3024 + i))) << (i * 8);
            }

            const auto host =
                    passion     ? decode_qnx_passion_host(hyp)
                    : qinggan11 ? decode_qnx_qinggan11_host(spec.adapter, hyp, sha256_bytes(hyp))
                                : decode_qnx_boot_stream(hyp.substr(0x5a108, end - 0x57108));
            const auto libc = read_qnx_imagefs_file(host, "lib64/libc.so.4"),
                       screen = read_qnx_imagefs_file(read_qnx_imagefs_file(ifs, "ifs_display.img"),
                                                      "lib64/libscreen.so.1");

            if (verify) {
                check(definition.at("adapter").at("hmi_navigation") == true,
                      "NAV profile required");

                if (theme) {
                    check(qinggan11 && spec.hmi_navigation && spec.theme_original_setters,
                          "Theme setters NAV adapter required");
                } else {
                    check(qinggan11 && spec.hmi_navigation && !spec.theme_original_setters,
                          "Free NAV adapter required");
                }

                const auto name = qnx_guest_modules_name(spec.adapter);
                check(definition.at("guest_modules") == name &&
                              name == (theme ? "qinggan11.theme-setters" : "qinggan11"),
                      "NAV module recipe");
                const auto pins = qnx_guest_module_pins(spec.adapter);
                const auto &files = pins.at("files");
                check(files.size() == 7 && qnx_guest_module_files(spec.adapter).size() == 7,
                      "NAV module count");
                check(definition.at("initial_native_state") == pins.at("initialNativeState") &&
                              pins.at("initialNativeState") == Json{{"eps_calibrationFlag", 1}},
                      "NAV initial state");
                auto require_export = [](const auto &symbols, const char *symbol) {
                    check(symbols.contains(symbol), "missing NAV ABI");
                };
                auto verify_export = [&](auto symbols, const char *symbol) {
                    require_export(symbols, symbol);
                    // Exercise the same guard on a reduced symbol set, never on modified OEM bytes.
                    symbols.erase(symbol);
                    check(failure([&] {
                              require_export(symbols, symbol);
                          }) == "missing NAV ABI",
                          "missing export accepted");
                };

                for (const auto &file : qnx_guest_module_files(spec.adapter)) {
                    const auto module = read(std::filesystem::path(argv[4]) /
                                             (qnx_guest_modules_name(spec.adapter) + "-" + file));
                    check(sha256_bytes(module) == files.at(file).at("sha256").get<std::string>(),
                          "candidate pin");

                    if (file == "front.so") {
                        verify_qnx_link_imports(module,
                                                {{"libc.so.4", libc}, {"libscreen.so.1", screen}});
                        qnx_link_exports(module, "libvoyemu-gl-client.so");
                        verify_export(qnx_link_exports(screen, "libscreen.so.1"),
                                      "screen_flush_context");
                    } else if (file.ends_with(".so")) {
                        verify_qnx_link_imports(module, {{"libc.so.4", libc}});

                        if (file == "observer.so") {
                            check_hmi_observer(module, true);
                            verify_export(qnx_link_exports(module, "libvoyemu-mcd-observer.so"),
                                          "voyemu_qnx_setting_ready_v1");
                        } else {
                            check(file == "virtual_wfd.so", "unexpected NAV library");
                            qnx_link_exports(module, "libopenwfd_qnx.so");
                        }
                    }

                    std::cout << file << " " << sha256_bytes(module) << " OK\n";
                }

                return 0;
            }

            std::cout << build_qnx_guest_modules(
                                 root, libc, screen, std::filesystem::absolute(argv[4]), false,
                                 spec.adapter,
                                 qinggan11 ? Json{{"eps_calibrationFlag", 1}} : Json::object())
                                 .dump()
                      << '\n';

            return 0;
        }

        for (const auto adapter : {qnx_adapter("free-11-chinese-20260731-7.3.1").adapter,
                                   qnx_adapter("free-11-chinese-20250710-6.11.1").adapter,
                                   qnx_adapter("free-11-russian-20260318-rc1").adapter,
                                   qnx_adapter("passion-11-russian-20260403-2.1.4.80").adapter,
                                   static_cast<QnxGuestAdapter>(99)}) {
            const auto error = failure_code([&] {
                build_qnx_guest_modules("relative", "", "", {}, true, adapter);
            });
            check(error == (adapter == static_cast<QnxGuestAdapter>(99) ? "QNX_GUEST_ADAPTER"
                                                                        : "QNX_GUEST_PATH"),
                  "adapter or path guard");
        }

        for (const auto adapter : {qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                   qnx_adapter("passion-11-russian-20260403-2.1.4.80").adapter}) {
            check(failure_code([&] {
                      build_qnx_guest_modules("relative", "", "", {}, true, adapter,
                                              Json{{"eps_calibrationFlag", 1}});
                  }) == "QNX_GUEST_INITIAL_STATE_ADAPTER",
                  "native fixture reached a foreign adapter");
            check(failure_code([&] {
                      build_qnx_guest_recipe("relative", {}, {}, true, adapter,
                                             Json{{"eps_calibrationFlag", 1}});
                  }) == "QNX_GUEST_INITIAL_STATE_ADAPTER",
                  "native fixture reached a foreign recipe");
        }

        for (const auto &value : Json::array({-1, 4, 1.0, "1"})) {
            check(failure_code([&] {
                      build_qnx_guest_modules("relative", "", "", {}, true,
                                              qnx_adapter("free-11-chinese-20260731-7.3.1").adapter,
                                              Json{{"eps_calibrationFlag", value}});
                  }) == "QNX_QINGGAN11_INITIAL_STATE",
                  "invalid native fixture reached preparation");
        }

        {
            /* The guest ldqnx preloader reads a full page per PT_GNU_RELRO segment; a file ending
             * short of the last relro page fails preload ("Could not preload library", fatal).
             * The link uses -z norelro, so no PT_GNU_RELRO is emitted; this guard is the
             * regression for both sides of the rule. */
            const auto page = 0x1000ULL, vaddr = 0x1000ULL, offset = 0x1000ULL,
                       memsz = 0xa50ULL; /* required page-rounded read: 0x2000 bytes from file
                                            offset 0x1000 */
            (void)page;
            auto elf = [&](const std::filesystem::path &target, std::size_t size) {
                std::string bytes(size, 0);
                bytes[0] = 0x7f;
                bytes[1] = 'E';
                bytes[2] = 'L';
                bytes[3] = 'F';
                bytes[4] = 2;
                bytes[5] = 1;
                const auto phoff = 64ULL, phentsize = 56ULL, phnum = 1ULL;

                for (int i = 0; i < 8; ++i) {
                    bytes[32 + i] = static_cast<char>((phoff >> (8 * i)) & 0xff);
                }

                bytes[54] = static_cast<char>(phentsize);
                bytes[55] = static_cast<char>(phentsize >> 8);
                bytes[56] = static_cast<char>(phnum);
                bytes[57] = static_cast<char>(phnum >> 8);
                const auto put = [&](std::size_t at, unsigned long long v) {
                    for (int i = 0; i < 8; ++i) {
                        bytes[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
                    }
                };
                put(phoff, 0x6474e552);
                put(phoff + 8, offset);
                put(phoff + 16, vaddr);
                put(phoff + 24, vaddr);
                put(phoff + 40, memsz);
                write(target, bytes);
            };
            ScratchDirectory scratch("voyemu-ram64-relro");
            const auto passing = scratch.path() / "passing.elf",
                       failing = scratch.path() / "failing.elf";
            elf(passing, 0x2000);
            elf(failing, 0x2000 - 1);
            check(elf64_gnu_relro_covers_page_rounded_read(passing),
                  "relro page-rounded read rejected a covering guest carrier");
            check(!elf64_gnu_relro_covers_page_rounded_read(failing),
                  "short relro tail accepted for preload");
            scratch.cleanup();
        }

        check(!failure([] {
                   build_qnx_guest_modules(
                           "relative", "", "", {}, false,
                           qnx_platform_adapter(QnxGuestPlatform::qinggan09).adapter);
               }).empty(),
              "relative root accepted");

        // A source receipt names the module set of its hardware adapter by the digest of its pins.
        // Adapters that share a module set share its digest.
        std::set<std::string> digests, sets;

        for (const auto &spec : qnx_adapter_registry) {
            digests.insert(qnx_guest_modules_digest(spec.name));
            sets.insert(std::string(spec.modules));
        }

        check(digests.size() == sets.size(), "module set digest per module set");
        check(failure_code([] {
                  qnx_guest_modules_digest("sa8155-unknown");
              }) == "QNX_GUEST_ADAPTER",
              "module set digest of an unknown adapter");

        // Every registered adapter has a complete pinned module set whose assets name their
        // files, and every published set belongs to an adapter.
        std::set<std::string> used;

        for (const auto &spec : qnx_adapter_registry) {
            const auto adapter = spec.adapter;
            const auto &pins = qnx_guest_module_pins(adapter);
            used.insert(qnx_guest_modules_name(adapter));
            check(pins.at("files").size() == qnx_guest_module_files(adapter).size(),
                  "module pin set");

            for (const auto &file : qnx_guest_module_files(adapter)) {
                const auto url = pins.at("files").at(file).at("url").get<std::string>();
                check(url.ends_with("/" + qnx_guest_modules_name(adapter) + "-" + file),
                      "module asset name");
            }
        }

        for (const auto &[name, pins] :
             embedded_toolchain_manifest().at("qnxGuestModules").items()) {
            check(used.contains(name), "published module set of no adapter");
        }

        ScratchDirectory installation("qnx-guest-test");
        const auto &scratch = installation.path();
        const auto adapter = qnx_adapter("free-09-chinese-20260106-6.0.3").adapter;
        const auto modules = qnx_guest_module_files(adapter);
        Json fixture = {{"initialNativeState", Json::object()}, {"files", Json::object()}};

        for (const auto &file : modules) {
            fixture["files"][file] = {{"url", "https://example.invalid/" + file},
                                      {"sha256", sha256_bytes("module " + file)}};
        }

        const DownloadTransport missing = [](const DownloadPin &, const DownloadSink &) {
            throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
        };
        const DownloadTransport unreachable = [](const DownloadPin &, const DownloadSink &) {
            throw os::HttpsFailure(os::HttpsFailure::Kind::unreachable, 0, "fixture");
        };
        check(failure([&] {
                  install_qnx_guest_modules(scratch,
                                            qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                            fixture, true);
              }).starts_with("DOWNLOAD_OFFLINE:"),
              "missing module download is reported offline");
        check(failure([&] {
                  install_qnx_guest_modules(scratch,
                                            qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                            fixture, false, missing);
              }).starts_with("ASSET_MISSING:"),
              "unpublished module assets are missing; nothing is built");
        check(failure([&] {
                  install_qnx_guest_modules(scratch,
                                            qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                            fixture, false, unreachable);
              }).starts_with("DOWNLOAD_HTTP: no connection"),
              "a network failure keeps its error");
        check(!std::filesystem::exists(scratch / ".local/toolchains/qnx-guest") ||
                      std::filesystem::is_empty(scratch / ".local/toolchains/qnx-guest"),
              "a failed installation installs nothing");
        const DownloadTransport serve = [&](const DownloadPin &pin, const DownloadSink &sink) {
            sink("module " + pin.url.substr(pin.url.rfind('/') + 1));
        };
        const auto installed = install_qnx_guest_modules(
                scratch, qnx_adapter("free-09-chinese-20260106-6.0.3").adapter, fixture, false,
                serve);
        const auto module_path = [&](const std::string &name) {
            return tool_file(scratch, fixture.at("files").at(name).at("sha256").get<std::string>(),
                             ToolFile::module);
        };
        check(installed.parent_path() == pinned_asset_cache(scratch) &&
                      read_private_json(installed).at("files").at("front.so") ==
                              sha256_bytes("module front.so") &&
                      read(module_path("front.so")) == "module front.so" &&
                      !std::filesystem::exists(scratch / ".local/toolchains/qnx-guest"),
              "released module assets are installed by their pins");
        check(install_qnx_guest_modules(scratch,
                                        qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                        fixture, true) == installed,
              "installed module set reused offline");

        if (!os::host_windows) {
            for (const auto &file : {installed, module_path("front.so")}) {
                const auto mode = std::filesystem::status(file).permissions();
                const auto bytes = read(file);
                std::filesystem::permissions(file, std::filesystem::perms::all);
                check(!failure([&] {
                           install_qnx_guest_modules(scratch, adapter, fixture, true);
                       }).empty() &&
                              read(file) == bytes &&
                              std::filesystem::status(file).permissions() ==
                                      std::filesystem::perms::all,
                      "unsafe guest cache accepted or repaired");
                std::filesystem::permissions(file, mode);
            }
        }

        write(module_path("observer.so"), "changed");
        check(failure([&] {
                  install_qnx_guest_modules(scratch,
                                            qnx_adapter("free-09-chinese-20260106-6.0.3").adapter,
                                            fixture, true);
              }).starts_with("QNX_GUEST_MODULES:"),
              "changed installed module rejected");
        installation.cleanup();
        const auto zig = pinned_zig(project);

        if (!std::filesystem::is_regular_file(zig)) {
            std::cout << "QNX guest recipe skipped: the pinned Zig is not installed\n";
            std::cout << "QNX guest module guards passed\n";

            return 0;
        }

        // The recipe reproduces the pinned Free A9 set without OEM input or NDK.
        // Give the recipe its own checkout so its required work root stays inside scratch.
        ScratchDirectory recipe("qnx-guest-recipe-test");
        const auto source = recipe.path() / "src/guest/qnx";
        const auto cache = pinned_asset_cache(recipe.path());
        const auto work = recipe.path() / ".local/work";
        ensure_private_directory(source);
        ensure_private_directory(cache);
        ensure_private_directory(work);
        const auto stage = [&](const std::filesystem::path &directory, const std::string &name) {
            const std::filesystem::path file(name);
            check(file.has_filename() && file == file.filename() && file != "." && file != "..",
                  "recipe input name");
            const auto input = project / directory.lexically_relative(recipe.path()) / file;
            check(std::filesystem::is_regular_file(std::filesystem::symlink_status(input)),
                  "ordinary recipe input required");
            std::filesystem::copy_file(input, directory / file);
        };
        stage(source, "component.json");
        const auto definition = read_private_json(source / "component.json", 128 * 1024);

        for (const auto &name : definition.at("sources")) {
            stage(source, name.get<std::string>());
        }

        for (const auto &header : definition.at("headers")) {
            stage(cache, "source-" + header.at("sha256").get<std::string>());
        }

        const auto receipt = build_qnx_guest_recipe(
                recipe.path(), zig, work / "modules", true,
                qnx_adapter("free-09-chinese-20260106-6.0.3").adapter, Json::object());
        check(!receipt.contains("source_inputs"),
              "guest recipe receipt must not pin repository sources");
        const auto &pins =
                embedded_toolchain_manifest()
                        .at("qnxGuestModules")
                        .at(std::string(qnx_adapter("free-09-chinese-20260106-6.0.3").modules));

        for (const auto &file : modules) {
            const auto &actual = receipt.at("files").at(file);
            const auto &expected = pins.at("files").at(file).at("sha256");

            if (actual != expected) {
                throw std::runtime_error("recipe output differs from qnxGuestModules: " + file +
                                         " actual SHA256=" + actual.get<std::string>() +
                                         " expected SHA256=" + expected.get<std::string>());
            }
        }

        const auto front = read(work / "modules/front.so"),
                   observer = read(work / "modules/observer.so");
        const auto imports = qnx_link_imports(front);
        check(imports.needed == std::vector<std::string>{"libc.so.4", "libscreen.so.1"} &&
                      !imports.strong.empty() && imports.strong.contains("screen_create_context"),
              "front imports stay undefined for the guest libraries");
        check(qnx_link_imports(observer).needed == std::vector<std::string>{"libc.so.4"},
              "observer needs only libc");
        std::set<std::string> c_names, screen_names;

        for (const auto &name : imports.strong) {
            (name.starts_with("screen_") ? screen_names : c_names).insert(name);
        }

        for (const auto &name : qnx_link_imports(observer).strong) {
            c_names.insert(name);
        }

        const auto libc = library(zig, work, "libc.so.4", c_names),
                   screen = library(zig, work, "libscreen.so.1", screen_names);
        verify_qnx_link_imports(front, {{"libc.so.4", libc}, {"libscreen.so.1", screen}});
        verify_qnx_link_imports(observer, {{"libc.so.4", libc}});
        check(failure([&] {
                  verify_qnx_link_imports(front, {{"libc.so.4", libc}});
              }).starts_with("QNX_LINK_NEEDED:"),
              "missing guest library accepted");
        auto partial = c_names;
        partial.erase(partial.begin());
        const auto short_libc = library(zig, work, "libc.so.4", partial);
        check(failure([&] {
                  verify_qnx_link_imports(observer, {{"libc.so.4", short_libc}});
              }).starts_with("QNX_LINK_IMPORT:"),
              "import absent from the OEM library accepted");
        // The OEM data lands in the reserved section as plain data; nothing else changes.
        const std::string baseline = "#!/bin/sh\nmount /\nclusterboot &\necho done\n";
        std::string original(4096, '\0');
        original.replace(0, 6,
                         std::string("\x7f"
                                     "ELF\x02\x01",
                                     6));
        original[18] = static_cast<char>(183);
        original.replace(1000, 5, "tools");
        const auto patched = qnx_qinggan09_front_oem_data(front, baseline, original);
        check(patched.size() == front.size(), "OEM data changes the module size");
        QnxElfSection section;

        for (const auto &item : qnx_elf_sections(patched)) {
            if (item.name == ".voyemu_oem") {
                section = item;
            }
        }

        check(section.size == qnx_qinggan09_oem_capacity && (section.flags & 2) != 0,
              "reserved OEM section");
        const auto at = section.offset;
        check(patched.substr(at, 8) == "VOYEMUOD" && word(patched, at + 8) == baseline.size() &&
                      word(patched, at + 12) == original.size() &&
                      word(patched, at + 20) == qnx_qinggan09_oem_capacity &&
                      patched.substr(at + 32, baseline.size()) == baseline,
              "OEM section header and baseline");
        const auto packed = patched.substr(at + 32 + baseline.size(), word(patched, at + 16));
        std::string unpacked;

        for (std::size_t in = 0; in < packed.size();) {
            const auto token = static_cast<unsigned char>(packed[in++]);
            const std::size_t n = (token & 127U) + 1;
            unpacked += token & 128U ? std::string(n, '\0') : packed.substr(in, n);
            in += token & 128U ? 0 : n;
        }

        check(unpacked == original, "packed sysmgrtool unpacks to the original");
        check(patched.substr(0, at) == front.substr(0, at) &&
                      patched.substr(at + section.size) == front.substr(at + section.size),
              "OEM data written outside its section");
        check(qnx_link_imports(patched).strong == imports.strong,
              "OEM data changed the module imports");
        check(failure_code([&] {
                  qnx_qinggan09_front_oem_data(patched, baseline, original);
              }) == "QNX_GUEST_OEM_SECTION",
              "filled OEM section accepted twice");
        check(failure([&] {
                  qnx_qinggan09_front_oem_data(
                          front, baseline,
                          std::string(original) + std::string(4, '\0') +
                                  std::string(qnx_qinggan09_oem_capacity, 'x'));
              }).starts_with("QNX_"),
              "OEM data beyond the section accepted");
        check(failure_code([&] {
                  qnx_qinggan09_front_oem_data(observer, baseline, original);
              }) == "QNX_LINK_ELF_SECTIONS" ||
                      failure_code([&] {
                          qnx_qinggan09_front_oem_data(observer, baseline, original);
                      }) == "QNX_GUEST_OEM_SECTION",
              "module without the OEM section accepted");
        recipe.cleanup();
        std::cout << "QNX guest source build preflight guards passed\n";

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}

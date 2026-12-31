#include "native_component.hpp"
#include "base_image.hpp"
#include "download.hpp"
#include "native_bridge.hpp"
#include "native_ndk_fixture.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "profile_catalog.hpp"
#include "qnx_link_interface.hpp"
#include "source_edits.hpp"
#include "toolchain_manifest.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <vector>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

static void check_target(const std::filesystem::path &root, const std::string &id,
                         const std::string &name, const Json &source, const Json &entry,
                         const Json &declared_pins) {
    const auto profile = authoring_profile(root, id, name);
    const auto &target = profile.at("target");
    const auto guest = native_base_identity(profile.at("android"));
    const auto oem = native_base_identity(source.at("android"));

    check(target.at("name") == name && target.at("guestAbi") == entry.at("guestAbi") &&
                  target.at("guestAbi") == guest.abi && guest.api == oem.api &&
                  target.at("preparation") == "sdk",
          "target differs from its SDK base");
    const bool translated = guest.abi != oem.abi;

    if (translated) {
        check(guest.api == 30 && guest.abi == "x86_64" && oem.abi == "arm64-v8a" &&
                      target.at("androidBase") == "android-30-x86_64" &&
                      target.at("oemRecipeAbi") == oem.abi &&
                      profile.at("android").at("native_bridge") == "android-30-x86_64" &&
                      native_bridge_descriptor(root, profile).is_object(),
              "missing translated OEM recipe or bridge");
    } else {
        check(!target.contains("oemRecipeAbi"), "unexpected OEM ABI override");
    }

    // Resolve component additions and removals independently of authoring_profile.
    auto declared = source.value("components", Json::object());
    auto overrides = source.value("recipe", Json::object()).value("components", Json::object());
    overrides.update(entry.value("recipe", Json::object()).value("components", Json::object()));
    declared.merge_patch(overrides);
    check(declared == profile.value("components", Json::object()), "target components differ");
    const auto &pins = embedded_toolchain_manifest().at("androidNativeComponents");

    for (const auto &[component, path] : declared.items()) {
        const auto recipe = read_private_json(
                profile_path(root, id, ProfileSection::components, path.get<std::string>()) /
                "component.json");

        if (recipe.value("type", "") != "native") {
            continue;
        }

        const auto abi = native_component_abi(recipe, guest.abi);
        const bool library = recipe.value("outputType", "shared-library") == "shared-library";
        const auto api = recipe.at("minSdk").get<unsigned>();
        check((api == 28 || api == 30) && (library ? api <= guest.api : api == guest.api) &&
                      abi == recipe.value("abi", std::string(guest.abi)) &&
                      (abi == guest.abi || (translated && library && abi == oem.abi)),
              "native handoff ABI or API");
        const auto key = native_component_pin(id, component, abi);
        check(key == id + "/" + component + (abi == "x86_64" ? "/x86_64" : ""),
              "wrong ABI pin key");
        const auto origin = native_component_origin(pins, key, recipe);
        auto asset = key;
        std::replace(asset.begin(), asset.end(), '/', '-');
        check(origin.at("asset").get<std::string>().ends_with(
                      "/" + asset + "-" + recipe.at("output").get<std::string>()) &&
                      origin.at("asset") == declared_pins.at(key).at("url") &&
                      origin.at("sha256") == declared_pins.at(key).at("sha256"),
              "wrong native asset");
        // Even valid bytes under the opposite ABI key must not satisfy this output.
        const auto other = id + "/" + component + (abi == "x86_64" ? "" : "/x86_64");
        try {
            (void)native_component_origin({{other, pins.at(key)}}, key, recipe);
            throw std::runtime_error("accepted the other ABI pin");
        } catch (const VoyemuError &e) {
            check(e.code() == "COMPONENT_PIN", "wrong ABI pin rejection");
        }

        std::cout << ' ' << component << ':' << abi;
    }
}

static void catalog_targets(const std::filesystem::path &root, int count, char **ids) {
    // CMake's ready authoring inputs are independent of the embedded enumeration.
    const auto manifest = read_private_json(root / "src/app/toolchain.json", 1 << 20);
    std::set<std::string> expected, seen;

    for (int i = 0; i < count; ++i) {
        const std::string id = ids[i];
        const auto source = authoring_profile(root, id);

        if (source.contains("targets")) {
            for (const auto &[name, entry] : source.at("targets").items()) {
                check(expected.insert(id + "/" + name).second, "duplicate declared target");
            }
        }
    }

    for (const auto &item : embedded_profile_catalog()) {
        const auto &source = item.at("definition");

        if (!source.contains("targets")) {
            continue;
        }

        const auto id = item.at("id").get<std::string>();

        for (const auto &[name, entry] : source.at("targets").items()) {
            const auto key = id + "/" + name;
            check(expected.contains(key) && seen.insert(key).second,
                  "unknown or duplicate embedded target");
            std::cout << key << ':' << std::flush;
            check_target(root, id, name, source, entry, manifest.at("androidNativeComponents"));
            std::cout << '\n';
        }
    }

    check(seen == expected, "missing embedded target");
}

int main(int argc, char **argv) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "--catalog-targets") {
            check(argc >= 4, "catalog root and profile identifiers required");
            catalog_targets(std::filesystem::canonical(argv[2]), argc - 3, argv + 3);

            return 0;
        }

        if (argc > 1 && (std::string_view(argv[1]) == "--target=aarch64-linux-android28" ||
                         std::string_view(argv[1]) == "--target=x86_64-linux-android28")) {
            std::filesystem::path fixture, output;
            std::vector<std::string> args;

            for (int i = 1; i < argc; ++i) {
                const std::string arg = argv[i];
                args.push_back(arg);

                if (arg.starts_with("-I") && fixture.empty()) {
                    fixture = arg.substr(2);
                }

                if (arg == "-o" && i + 1 < argc) {
                    output = argv[++i];
                }
            }

            auto has = [&](const char *value) {
                return std::find(args.begin(), args.end(), value) != args.end();
            };

            // A guest library stub: an empty shared object that carries only its soname.
            if (fixture.empty()) {
                check(has("-shared") && has("-nostdlib"), "guest stub arguments");
                std::ofstream(output, std::ios::binary) << "stub";

                return 0;
            }

            const bool executable = read_private_json(fixture.parent_path() / "component.json")
                                            .value("outputType", std::string{}) == "executable";
            check((has("--target=aarch64-linux-android28") ||
                   has("--target=x86_64-linux-android28")) &&
                          (executable ? (has("-pie") && has("-fPIE") && !has("-shared"))
                                      : (has("-shared") && has("-fPIC") && !has("-pie"))),
                  "native compiler arguments match output type");

            if (std::filesystem::exists(fixture / "mutate-source")) {
                std::ofstream(fixture / "own.c") << "changed while compiling\n";
            }

            const auto x86 = fixture / "fixture-x86.elf";
            const auto binary = has("--target=x86_64-linux-android28") &&
                                                std::filesystem::exists(x86)
                                        ? x86
                                        : fixture / "fixture.elf";
            std::filesystem::copy_file(binary, output);

            return 0;
        }

        // Producer modes build one small fixture component: the bounded build allowance of
        // build_native_component covers it, so they keep no machine-sized reserve.
        if (argc == 6 && std::string_view(argv[1]) == "--build") {
            std::cout << build_native_component(std::filesystem::canonical(argv[2]),
                                                std::filesystem::canonical(argv[3]), argv[4],
                                                std::filesystem::path(argv[5]), 0)
                                 .dump(2)
                      << '\n';

            return 0;
        }

        // CI builds every native component of every profile into one flat release directory.
        if (argc == 5 && std::string_view(argv[1]) == "--recipe") {
            const auto root = std::filesystem::canonical(argv[2]);
            const auto compiler = std::filesystem::canonical(native_ndk_directory(root) /
                                                             native_ndk_tool("clang"));
            std::cout << build_native_component_recipe(root, compiler, sha256_file(compiler),
                                                       std::filesystem::absolute(argv[3]),
                                                       std::string_view(argv[4]) == "--offline")
                                 .dump(2)
                      << '\n';

            return 0;
        }

        // Every host builds the pinned bytes of a component from its recipe with its pinned NDK,
        // which differs per host in the identity strings of clang and LLD; no cache takes part.
        if (argc == 5 && std::string_view(argv[1]) == "--recipe-pin") {
            const auto root = std::filesystem::canonical(argv[2]);
            const std::string profile = argv[3], component = argv[4];
            const auto source = authoring_directory(root, profile) /
                                authoring_profile(root, profile)
                                        .at("components")
                                        .at(component)
                                        .get<std::string>();
            const auto compiler = std::filesystem::canonical(native_ndk_directory(root) /
                                                             native_ndk_tool("clang"));
            // The pin job lives in the runner's private TMPDIR, never in the checkout.
            const auto job = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("native-recipe-pin-" + random_token());
            struct Job {
                std::filesystem::path path;

                ~Job() {
                    std::error_code ignored;
                    std::filesystem::remove_all(path, ignored);
                }
            } owned{job};
            const auto receipt = build_native_component(
                    native_component_sources(root, source, job / (component + "-sources")),
                    compiler, sha256_file(compiler), job / component, 0);
            std::ifstream file(job / component / receipt.at("output").get<std::string>(),
                               std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>(file), {}};

            for (const auto &section : qnx_elf_sections(bytes)) {
                check(section.name != ".comment", "native component kept the host tool identity");
            }

            const auto definition = read_private_json(source / "component.json");
            const auto origin = native_component_origin(
                    embedded_toolchain_manifest().at("androidNativeComponents"),
                    native_component_pin(profile, component, receipt.at("abi").get<std::string>()),
                    definition);
            check(receipt.at("sha256") == origin.at("sha256"),
                  "native component recipe differs from its pin");
            std::cout << "native component recipe matches its pin: " << profile << '/' << component
                      << '\n';

            return 0;
        }

        // Installs the pinned native components of a profile and writes their Java handoff.
        if (argc == 5 && std::string_view(argv[1]) == "--handoff") {
            const auto root = std::filesystem::canonical(argv[2]);
            const std::string profile = argv[3];
            Json handoff = Json::object();
            const auto components = authoring_profile(root, profile).at("components");

            for (auto it = components.begin(); it != components.end(); ++it) {
                const auto definition =
                        read_private_json(profile_path(root, profile, ProfileSection::components,
                                                       it.value().get<std::string>()) /
                                          "component.json");

                if (definition.value("type", std::string{}) != "native") {
                    continue;
                }

                const auto receipt = install_native_component(
                        root, profile, it.key(),
                        embedded_toolchain_manifest().at("androidNativeComponents"), false);
                const auto proof = read_private_json(receipt);
                handoff[it.key()] = {{"receipt", receipt.string()},
                                     {"receipt_sha256", sha256_file(receipt)},
                                     {"output_type", proof.at("output_type")},
                                     {"abi", proof.at("abi")},
                                     {"output", proof.at("output")},
                                     {"sha256", proof.at("sha256")}};
            }

            write_private_json(std::filesystem::absolute(argv[4]), handoff);

            return 0;
        }

        const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                          ("voyemu-component-" + random_token());
        ensure_private_directory(root / "source/src");
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::filesystem::remove_all(path);
            }
        } cleanup{root};
        {
            std::ofstream file(root / "source/src/own.c");
            file << "int own(void){return 1;}\n";
        }
        const auto source = root / "source";
        write_private_json(source / "component.json",
                           {{"type", "apk"}, {"minSdk", 28}, {"output", "libown.so"}});
        bool recipe = false;
        try {
            build_native_component(source, root / "missing-compiler", std::string(64, '0'),
                                   root / "output", 0);
        } catch (const std::exception &error) {
            recipe = std::string_view(error.what()).starts_with("COMPONENT_RECIPE:");
        }

        check(recipe && !std::filesystem::exists(root / "output"),
              "wrong recipe cannot spawn compiler or create output");
        write_private_json(source / "component.json",
                           {{"type", "native"}, {"minSdk", 28}, {"output", "../escaped.so"}});
        bool path = false;
        try {
            build_native_component(source, root / "missing-compiler", std::string(64, '0'),
                                   root / "output", 0);
        } catch (const std::exception &error) {
            path = std::string_view(error.what()).starts_with("COMPONENT_OUTPUT:");
        }

        check(path && !std::filesystem::exists(root / "output"),
              "unsafe output rejected before compiler lookup");

        for (const auto &[kind, output] :
             std::vector<std::pair<std::string, std::string>>{{"unknown", "libown.so"},
                                                              {"executable", "../own"},
                                                              {"executable", "libown.so"}}) {
            write_private_json(
                    source / "component.json",
                    {{"type", "native"}, {"minSdk", 28}, {"outputType", kind}, {"output", output}});
            bool rejected = false;
            try {
                build_native_component(source, root / "missing-compiler", std::string(64, '0'),
                                       root / "output", 0);
            } catch (const std::exception &error) {
                const std::string_view message = error.what();
                rejected = message.starts_with("COMPONENT_RECIPE:") ||
                           message.starts_with("COMPONENT_OUTPUT:");
            }

            check(rejected && !std::filesystem::exists(root / "output"),
                  "unknown kind or unsafe executable output rejected before compiler lookup");
        }

        write_private_json(source / "component.json", {{"type", "native"},
                                                       {"minSdk", 28},
                                                       {"outputType", "executable"},
                                                       {"output", "model"}});
        std::array<unsigned char, 512> executable{};
        auto put = [&](int at, std::uint64_t value, int size) {
            for (int i = 0; i < size; ++i) {
                executable[at + i] = static_cast<unsigned char>(value >> (8 * i));
            }
        };
        executable[0] = 127;
        executable[1] = 'E';
        executable[2] = 'L';
        executable[3] = 'F';
        executable[4] = 2;
        executable[5] = 1;
        executable[6] = 1;
        put(16, 3, 2);
        put(18, 183, 2);
        put(20, 1, 4);
        put(24, 0x10140, 8);
        put(32, 64, 8);
        put(52, 64, 2);
        put(54, 56, 2);
        put(56, 3, 2);
        put(64, 1, 4);
        put(68, 5, 4);
        put(80, 0x10000, 8);
        put(96, 512, 8);
        put(104, 512, 8);
        put(112, 4096, 8);
        put(120, 3, 4);
        put(128, 240, 8);
        put(136, 0x100f0, 8);
        put(152, 21, 8);
        put(160, 21, 8);
        put(176, 2, 4);
        put(184, 272, 8);
        put(192, 0x10110, 8);
        put(208, 32, 8);
        put(216, 32, 8);
        put(272, 0x6ffffffb, 8);
        put(280, 0x08000000, 8);
        const std::string interpreter = "/system/bin/linker64";
        std::copy(interpreter.begin(), interpreter.end(), executable.begin() + 240);
        const auto compiler = std::filesystem::canonical(argv[0]);
        const auto pin = sha256_file(compiler);
        auto run_fixture = [&](const char *name, bool success) {
            std::ofstream file(source / "src/fixture.elf", std::ios::binary);
            file.write(reinterpret_cast<const char *>(executable.data()), executable.size());
            file.close();
            bool built = false;
            try {
                const auto result = build_native_component(source, compiler, pin, root / name, 0);
                built = result.value("output_type", std::string{}) == "executable";
            } catch (const std::exception &error) {
                if (!std::string_view(error.what()).starts_with("COMPONENT_ELF:")) {
                    throw;
                }
            }

            check(built == success, "executable ELF validation");

            if (!success) {
                check(!std::filesystem::exists(root / name), "invalid ELF stage cleaned");
            }
        };
        // Exercise the real producer space gate with controlled available bytes.
        {
            std::ofstream file(source / "src/fixture.elf", std::ios::binary);
            file.write(reinterpret_cast<const char *>(executable.data()), executable.size());
        }

        {
            const auto old_root = root / "legacy";
            const auto profile = old_root / "profiles/test";
            ensure_private_directory(profile / "components/run");
            write_private_json(profile / "profile.json",
                               {{"local", true}, {"components", {{"run", "components/run"}}}});
            write_private_json(profile / "components/run/component.json",
                               read_private_json(source / "component.json"));
            const auto sha = sha256_file(source / "src/fixture.elf");
            const Json pins{{"test/run",
                             {{"sha256", sha}, {"url", "https://example.invalid/test-run-model"}}}};
            const auto legacy = old_root / ".local/toolchains/android-native" / sha / "model";
            ensure_private_directory(legacy.parent_path());
            std::filesystem::copy_file(source / "src/fixture.elf", legacy);
            check(selected_android_asset(old_root, sha, "model").empty(), "ignore old ELF");
            const auto receipt = install_native_component(
                    old_root, "test", "run", pins, false, [&](const auto &, const auto &sink) {
                        std::ifstream in(source / "src/fixture.elf", std::ios::binary);
                        sink(std::string(std::istreambuf_iterator<char>(in), {}));
                    });
            const auto handoff = receipt.parent_path() / "model";
            const auto installed = android_asset_path(old_root, sha, "model");
            check(sha256_file(handoff) == sha && sha256_file(installed) == sha &&
                          read_private_json(receipt).at("output_type") == "executable",
                  "flat executable installation");
            using P = std::filesystem::perms;
            check(os::host_windows ||
                          (std::filesystem::status(handoff).permissions() == P::owner_all &&
                           std::filesystem::status(installed).permissions() ==
                                   (P::owner_read | P::owner_write)),
                  "only the named handoff is executable");
        }

        {
            // A warm native cache refuses a workspace inside the store before any write: no
            // transfer appears and the store keeps its file.
            const auto guard_root = root / "workspace-guard";
            const auto profile = guard_root / "profiles/test";
            ensure_private_directory(profile / "components/run");
            write_private_json(profile / "profile.json",
                               {{"local", true}, {"components", {{"run", "components/run"}}}});
            write_private_json(profile / "components/run/component.json",
                               read_private_json(source / "component.json"));
            const auto guard_sha = sha256_file(source / "src/fixture.elf");
            const Json guard_pins{
                    {"test/run",
                     {{"sha256", guard_sha}, {"url", "https://example.invalid/test-run-model"}}}};
            const auto store = guard_root / ".local/toolchains";
            ensure_private_directory(store);
            const auto warm = android_asset_path(guard_root, guard_sha, "model");
            std::filesystem::copy_file(source / "src/fixture.elf", warm);
            using P = std::filesystem::perms;
            std::filesystem::permissions(warm, P::owner_read | P::owner_write);
            const auto original_mode = std::filesystem::status(warm).permissions();
            check(os::host_windows || original_mode == (P::owner_read | P::owner_write),
                  "POSIX warm cache starts private");
            const auto *env = std::getenv("VOYEMU_WORK_DIR");
            const std::string saved = env ? env : "";
            const auto refuse = [&](const std::filesystem::path &inside) {
                check(os::set_environment_variable("VOYEMU_WORK_DIR", inside.string()),
                      "set VOYEMU_WORK_DIR");
                bool refused = false;

                try {
                    (void)install_native_component(guard_root, "test", "run", guard_pins, true);
                } catch (const VoyemuError &error) {
                    refused = error.code() == "DOWNLOAD_CACHE";
                }

                auto names = std::vector<std::string>{warm.filename().string()};

                if (inside != store) {
                    names.push_back(inside.filename().string());
                }

                std::sort(names.begin(), names.end());
                auto found = std::vector<std::string>{};

                for (const auto &entry : std::filesystem::directory_iterator(store)) {
                    found.push_back(entry.path().filename().string());
                }

                std::sort(found.begin(), found.end());
                check(refused && found == names &&
                              !std::filesystem::exists(guard_root / ".local/work") &&
                              !std::filesystem::exists(store / "tmp") &&
                              sha256_file(warm) == guard_sha &&
                              std::filesystem::status(warm).permissions() == original_mode,
                      "a warm native cache refuses a workspace inside the store");
            };
            refuse(store);
            ensure_private_directory(store / "sub");
            refuse(store / "sub");
            check(os::set_environment_variable("VOYEMU_WORK_DIR", saved),
                  "restore VOYEMU_WORK_DIR");
        }

        for (const std::uint64_t floor : std::vector<std::uint64_t>{8ULL << 30, 20ULL << 30}) {
            const auto required = floor + (256ULL << 20);
            const auto suffix = std::to_string(floor);
            const auto accepted = root / ("space-exact-" + suffix),
                       rejected = root / ("space-short-" + suffix);
            const auto proof = build_native_component(source, compiler, pin, accepted, floor, [&] {
                return required;
            });
            check(proof.value("output_type", std::string{}) == "executable" &&
                          std::filesystem::exists(accepted / "receipt.json"),
                  "exact native space boundary accepts");
            bool denied = false;
            try {
                build_native_component(source, compiler, pin, rejected, floor, [&] {
                    return required - 1;
                });
            } catch (const std::exception &error) {
                denied = std::string_view(error.what()).starts_with("COMPONENT_SPACE:");
            }

            check(denied && !std::filesystem::exists(rejected),
                  "one byte below native space boundary rejects without destination");
        }

        {
            const auto rejected = root / "space-overflow";
            bool called = false, denied = false;
            try {
                build_native_component(source, compiler, pin, rejected,
                                       std::numeric_limits<std::uint64_t>::max(), [&] {
                                           called = true;

                                           return std::numeric_limits<std::uint64_t>::max();
                                       });
            } catch (const std::exception &error) {
                denied = std::string_view(error.what()).starts_with("COMPONENT_SPACE:");
            }

            check(denied && !called && !std::filesystem::exists(rejected),
                  "overflow rejects before measuring space or creating destination");
        }
        run_fixture("valid", true);
        put(64, 0, 4);
        run_fixture("no-load", false);
        put(64, 1, 4);
        put(18, 62, 2);
        run_fixture("wrong-abi", false);
        put(18, 183, 2);
        put(16, 2, 2);
        run_fixture("wrong-type", false);
        put(16, 3, 2);
        put(24, 0x10200, 8);
        run_fixture("bad-entry", false);
        put(24, 0x10140, 8);
        put(68, 4, 4);
        run_fixture("non-executable-entry", false);
        put(68, 5, 4);
        put(104, 511, 8);
        run_fixture("load-filesz-exceeds-memsz", false);
        put(104, 512, 8);
        put(112, 3, 8);
        run_fixture("bad-alignment", false);
        put(112, 4096, 8);
        put(80, UINT64_MAX - 100, 8);
        run_fixture("address-overflow", false);
        put(80, 0x10000, 8);
        put(128, 500, 8);
        run_fixture("unmapped-interpreter", false);
        put(128, 240, 8);
        put(192, 0x10200, 8);
        run_fixture("unmapped-dynamic", false);
        put(192, 0x10110, 8);
        put(120, 0, 4);
        run_fixture("no-interpreter", false);
        put(120, 3, 4);
        executable[240] = 'x';
        run_fixture("wrong-interpreter", false);
        executable[240] = '/';
        put(280, 0, 8);
        run_fixture("not-pie", false);
        put(280, 0x08000000, 8);
        put(32, 255, 8);
        run_fixture("bad-headers", false);
        put(32, 64, 8);
        executable[6] = 0;
        run_fixture("bad-ident-version", false);
        executable[6] = 1;
        put(20, 0, 4);
        run_fixture("bad-elf-version", false);
        put(20, 1, 4);
        put(52, 0, 2);
        run_fixture("bad-header-size", false);
        put(52, 64, 2);
        write_private_json(source / "component.json",
                           {{"type", "native"}, {"minSdk", 28}, {"output", "libown.so"}});
        const auto shared_default = build_native_component(source, compiler, pin,
                                                           root / "shared-default", 0);
        check(!shared_default.contains("sources") && !shared_default.contains("source_tree_sha256"),
              "native output receipt must not persist repository source pins");
        std::ifstream fixture_input(source / "src/fixture.elf", std::ios::binary);
        const std::string fixture_before{std::istreambuf_iterator<char>(fixture_input), {}};
        fixture_input.close();
        { std::ofstream(source / "src/fixture.elf", std::ios::binary | std::ios::app) << 'x'; }
        const auto changed_source = build_native_component(source, compiler, pin,
                                                           root / "changed-source", 0);
        check(changed_source.at("sha256") != shared_default.at("sha256"),
              "a fresh component build consumes changed inputs instead of old output");
        {
            std::ofstream file(source / "src/fixture.elf", std::ios::binary);
            file.write(fixture_before.data(), fixture_before.size());
        }
        { std::ofstream(source / "src/mutate-source") << "mutate fixture while compiling\n"; }
        bool race_rejected = false;
        try {
            build_native_component(source, compiler, pin, root / "changed-during-build", 0);
        } catch (const VoyemuError &error) {
            race_rejected = std::string_view(error.what()).starts_with("COMPONENT_CHANGED:");
        }

        check(race_rejected && !std::filesystem::exists(root / "changed-during-build"),
              "source changes during compilation reject and clean incomplete output");
        std::filesystem::remove(source / "src/mutate-source");
        std::ofstream(source / "src/own.c") << "int own(void){return 1;}\n";
        write_private_json(source / "component.json", {{"type", "native"},
                                                       {"minSdk", 28},
                                                       {"outputType", "shared-library"},
                                                       {"output", "libown.so"}});
        const auto shared_explicit = build_native_component(source, compiler, pin,
                                                            root / "shared-explicit", 0);
        check(!shared_default.contains("output_type") && !shared_explicit.contains("output_type") &&
                      shared_default.at("sha256") == shared_explicit.at("sha256"),
              "shared output type retains legacy receipt and bytes");
        const auto stage_arguments = [](Json arguments, const std::filesystem::path &stage) {
            check(arguments.size() >= 4 && arguments.at(arguments.size() - 2) == "-o" &&
                          arguments.back() == (stage / "libown.so").string(),
                  "shared compiler output belongs to its stage");
            arguments.back() = "<stage>/libown.so";
            unsigned scripts = 0;

            for (std::size_t i = 0; i < arguments.size(); ++i) {
                const auto argument = arguments[i].get<std::string>();

                if (argument.starts_with("--script=")) {
                    check(argument == "--script=" + (stage / "reproducible.ld").string() && i > 0 &&
                                  arguments[i - 1] == "-Xlinker",
                          "shared compiler uses its owned reproducible linker script");
                    arguments[i] = "--script=<stage>/reproducible.ld";
                    ++scripts;
                }
            }

            check(scripts == 1, "one reproducible linker script required");

            return arguments;
        };
        check(stage_arguments(shared_default.at("command"), root / "shared-default") ==
                      stage_arguments(shared_explicit.at("command"), root / "shared-explicit"),
              "shared compiler commands match");
        write_private_json(source / "component.json",
                           {{"type", "native"},
                            {"minSdk", 28},
                            {"output", "libown.so"},
                            {"guestLibs", Json::array({"/system/lib64/libgui.so"})}});
        bool inputs = false;
        try {
            build_native_component(source, root / "missing-compiler", std::string(64, '0'),
                                   root / "output", 0);
        } catch (const std::exception &error) {
            inputs = std::string_view(error.what()).starts_with("COMPONENT_RECIPE:");
        }

        check(inputs, "unmaterialized guest inputs cannot claim complete native build");
        write_private_json(source / "native-sources.json",
                           {{"schema", 1},
                            {"native", true},
                            {"files", 2},
                            {"definition_sha256", sha256_file(source / "component.json")},
                            {"source_tree_sha256", std::string(64, '0')}});
        bool changed = false;
        try {
            build_native_component(source, root / "missing-compiler", std::string(64, '0'),
                                   root / "output", 0);
        } catch (const std::exception &error) {
            changed = std::string_view(error.what()).starts_with("COMPONENT_INPUTS:");
        }

        check(changed && !std::filesystem::exists(root / "output"),
              "forged or stale materialization cannot compile or publish output");
        std::filesystem::remove(source / "native-sources.json");
        ensure_private_directory(root / "cache");
        materialize_native_component_sources(source, root / "cache", root / "materialized");
        // Guest libraries link as soname-only stubs, with imports left undefined for the linker.
        const auto stubbed = build_native_component(root / "materialized", compiler, pin,
                                                    root / "stubbed", 0);
        const auto args = stubbed.at("command").dump();
        check(stubbed.at("guest_sonames") == Json::array({"libgui.so"}) &&
                      !stubbed.at("materialized_source").contains("definition_sha256") &&
                      !stubbed.at("materialized_source").contains("source_tree_sha256") &&
                      stubbed.at("materialized_source").contains("external_tree_sha256") &&
                      args.find("-l:libgui.so") != std::string::npos &&
                      args.find("--no-undefined") == std::string::npos &&
                      !std::filesystem::exists(root / "stubbed/guest-stubs"),
              "guest library links as a soname stub without --no-undefined");
        // A component that declares sourceFiles compiles its local tree plus the common sources.
        const auto common = root / "profiles/common/components/shared/src";
        ensure_private_directory(common);
        {
            std::ofstream file(common / "shared.c");
            file << "int shared(void){return 2;}\n";
        }
        const auto component = root / "profiles/p/components/own";
        ensure_private_directory(component / "src");
        std::filesystem::copy_file(root / "source/src/own.c", component / "src/own.c");
        const Json local = {{"type", "native"}, {"minSdk", 28}, {"output", "libown.so"}};
        write_private_json(component / "component.json", local);
        check(native_component_sources(root, component, root / "unused") == component &&
                      !std::filesystem::exists(root / "unused"),
              "a component without sourceFiles builds from its own directory");
        auto declared = local;
        declared["sourceFiles"] = {
                {"src/shared.c", "voyemu/profiles/common/components/shared/src/shared.c"}};
        write_private_json(component / "component.json", declared);
        const auto shared = native_component_sources(root, component, root / "shared-1");
        check(shared == root / "shared-1" &&
                      sha256_file(shared / "src/shared.c") == sha256_file(common / "shared.c") &&
                      sha256_file(shared / "src/own.c") == sha256_file(component / "src/own.c") &&
                      sha256_file(shared / "component.json") ==
                              sha256_file(component / "component.json"),
              "declared common source joins the local tree");
        // A platform common directory shares C sources the same way.
        const auto platform = root / "profiles/common-platform/components/shared/src";
        ensure_private_directory(platform);
        {
            std::ofstream file(platform / "entry.c");
            file << "int entry(void){return 1;}\n";
        }
        declared["sourceFiles"] = {
                {"src/entry.c", "voyemu/profiles/common-platform/components/shared/src/entry.c"}};
        write_private_json(component / "component.json", declared);
        const auto platform_shared = native_component_sources(root, component, root / "shared-p");
        check(sha256_file(platform_shared / "src/entry.c") == sha256_file(platform / "entry.c"),
              "a declared platform common source joins the local tree");
        // Headers and C++ sources are shared the same way.
        {
            std::ofstream header(platform / "entry.h");
            header << "int entry(void);\n";
            std::ofstream source(platform / "main.cpp");
            source << "#include \"entry.h\"\nint main(){return entry();}\n";
        }
        declared["sourceFiles"] = {
                {"src/entry.c", "voyemu/profiles/common-platform/components/shared/src/entry.c"},
                {"src/entry.h", "voyemu/profiles/common-platform/components/shared/src/entry.h"},
                {"src/main.cpp", "voyemu/profiles/common-platform/components/shared/src/main.cpp"}};
        write_private_json(component / "component.json", declared);
        const auto headers = native_component_sources(root, component, root / "shared-h");
        check(sha256_file(headers / "src/entry.h") == sha256_file(platform / "entry.h") &&
                      sha256_file(headers / "src/main.cpp") == sha256_file(platform / "main.cpp"),
              "declared common headers and C++ sources join the local tree");
        const auto rejected = [&](const Json &files, bool external, const std::string &work) {
            auto definition = local;
            definition["sourceFiles"] = files;

            if (external) {
                definition["externalSources"] = Json::object();
            }

            write_private_json(component / "component.json", definition);
            try {
                native_component_sources(root, component, root / work);
            } catch (const VoyemuError &) {
                return true;
            }

            return false;
        };
        check(rejected({{"src/own.c", "voyemu/profiles/common/components/shared/src/shared.c"}},
                       false, "shared-2") &&
                      rejected({{"src/x.c", "voyemu/profiles/p/components/own/src/own.c"}}, false,
                               "shared-3") &&
                      rejected({{"src/x.c", "voyemu/profiles/common/components/shared/src/../x.c"}},
                               false, "shared-4") &&
                      rejected(
                              {{"src/x.txt", "voyemu/profiles/common/components/shared/src/x.txt"}},
                              false, "shared-5") &&
                      rejected({{"src/x.c",
                                 "voyemu/profiles/common/components/shared/src/shared.c"}},
                               true, "shared-6") &&
                      rejected(Json::object(), false, "shared-7") &&
                      rejected({{"src/x.c", "voyemu/profiles/commonx/components/shared/src/x.c"}},
                               false, "shared-8"),
              "shared sources overwrite nothing, stay in common sources and exclude external edits");
        // Local profiles remain buildable, but their components are not public release assets.
        write_private_json(component / "component.json", local);
        std::filesystem::copy_file(root / "shared-default/libown.so",
                                   component / "src/fixture.elf");
        write_private_json(root / "profiles/p/profile.json",
                           {{"components", {{"own", "components/own"}}}});
        const auto private_component = root / "profiles/private/components/own";
        ensure_private_directory(private_component / "src");
        std::filesystem::copy_file(component / "component.json",
                                   private_component / "component.json");
        std::filesystem::copy_file(component / "src/own.c", private_component / "src/own.c");
        std::filesystem::copy_file(component / "src/fixture.elf",
                                   private_component / "src/fixture.elf");
        write_private_json(root / "profiles/private/profile.json",
                           {{"local", true}, {"components", {{"own", "components/own"}}}});
        build_native_component(private_component, compiler, pin, root / "private-direct", 0);
        const auto private_binary = root / "private-direct/libown.so";
        const auto private_sha = sha256_file(private_binary);
        const Json private_pins{{"private/own",
                                 {{"sha256", private_sha},
                                  {"url", "https://example.invalid/private-own-libown.so"}}}};
        const auto direct = install_native_component(
                root, "private", "own", private_pins, false,
                [&](const DownloadPin &, const DownloadSink &sink) {
                    std::ifstream in(private_binary, std::ios::binary);
                    sink(std::string(std::istreambuf_iterator<char>(in), {}));
                });
        check(sha256_file(root / ".local/toolchains" /
                          ("android-native-" + private_sha + ".elf")) == private_sha &&
                      !std::filesystem::exists(root /
                                               ".local/toolchains/downloads/android-native") &&
                      !std::filesystem::exists(root / ".local/toolchains/android-native"),
              "native download is the installation");
        check(std::filesystem::is_regular_file(direct.parent_path() / "libown.so"),
              "local profile remains directly buildable and installable");
        check(os::host_windows ||
                      std::filesystem::status(direct.parent_path() / "libown.so").permissions() ==
                              (std::filesystem::perms::owner_read |
                               std::filesystem::perms::owner_write),
              "shared library handoff is not executable");
        auto unknown = local;
        unknown["outputType"] = "unknown";
        write_private_json(private_component / "component.json", unknown);
        bool invalid_type = false;
        try {
            (void)install_native_component(root, "private", "own", private_pins, true);
        } catch (const VoyemuError &error) {
            invalid_type = error.code() == "COMPONENT_RECIPE";
        }

        check(invalid_type, "unknown output type rejected on reuse");
        write_private_json(private_component / "component.json", local);
        auto unsafe = private_pins;
        unsafe["private/own"]["url"] = "http://example.invalid/private-own-libown.so";
        bool invalid_url = false;
        try {
            (void)install_native_component(root, "private", "own", unsafe, true);
        } catch (const VoyemuError &error) {
            invalid_url = error.code() == "DOWNLOAD_PIN";
        }

        check(invalid_url, "warm native cache requires HTTPS");
        bool malformed_pin = false;
        try {
            (void)install_native_component(root, "private", "own",
                                           {{"private/own", {{"sha256", private_sha}}}}, true);
        } catch (const VoyemuError &error) {
            malformed_pin = error.code() == "COMPONENT_PIN";
        }

        check(malformed_pin, "a pin without its asset URL is a pin error");

        // An unpublished asset is a download error; nothing is built in its place.
        {
            const Json unpublished_pins{
                    {"private/own",
                     {{"sha256", std::string(64, 'b')},
                      {"url", "https://example.invalid/private-own-libown.so"}}}};
            unsigned requests = 0;
            std::string code;
            try {
                (void)install_native_component(
                        root, "private", "own", unpublished_pins, false,
                        [&](const DownloadPin &, const DownloadSink &) {
                            ++requests;
                            throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
                        });
            } catch (const VoyemuError &error) {
                code = error.code();
            }

            check(code == "DOWNLOAD_HTTP" && requests > 0 &&
                          !std::filesystem::exists(
                                  android_asset_path(root, std::string(64, 'b'), "libown.so")),
                  "an unpublished asset stops with its download error and builds nothing");
        }

        // A native component is pinned only in androidNativeComponents.
        const auto pin_rejected = [&](const char *field, const Json &value) {
            auto definition = local;
            definition[field] = value;
            write_private_json(private_component / "component.json", definition);
            bool rejected = false;
            try {
                (void)install_native_component(root, "private", "own", private_pins, true);
            } catch (const VoyemuError &error) {
                rejected = error.code() == "COMPONENT_PIN";
            }

            write_private_json(private_component / "component.json", local);

            return rejected;
        };
        check(pin_rejected("sourceBuildSha256", private_sha) && pin_rejected("pin", "private/own"),
              "a pin alias or a source build digest in component.json is rejected");

        // Materialize a different output with the same SONAME, for a process running x86_64.
        const auto x86_component = root / "profiles/x86/components/own";
        ensure_private_directory(x86_component / "src");
        std::filesystem::copy_file(private_binary, x86_component / "src/fixture.elf");
        {
            std::fstream file(x86_component / "src/fixture.elf",
                              std::ios::binary | std::ios::out | std::ios::in);
            file.seekp(18);
            file.put(62);
        }
        std::filesystem::copy_file(component / "src/own.c", x86_component / "src/own.c");
        const auto x86_sha = sha256_file(x86_component / "src/fixture.elf");
        const auto x86_definition = Json{
                {"type", "native"}, {"minSdk", 28}, {"output", "libown.so"}, {"abi", "x86_64"}};
        write_private_json(x86_component / "component.json", x86_definition);
        write_private_json(root / "profiles/x86/profile.json",
                           {{"local", true},
                            {"android", {{"package", "system-images;android-30;default;x86_64"}}},
                            {"components", {{"own", "components/own"}}}});
        const auto x86 = build_native_component(x86_component, compiler, pin, root / "x86-compiler",
                                                0, {}, "x86_64");
        check(x86.at("abi") == "x86_64" &&
                      x86.at("command").at(0) == "--target=x86_64-linux-android28",
              "compiler target and ELF ABI of declared process");
        const Json x86_pins{{"x86/own/x86_64",
                             {{"sha256", x86_sha},
                              {"url", "https://example.invalid/x86-own-x86_64-libown.so"}}}};
        const auto x86_cache = android_asset_path(root, x86_sha, "libown.so");
        std::filesystem::copy_file(root / "x86-compiler/libown.so", x86_cache);
        std::filesystem::permissions(x86_cache, std::filesystem::perms::owner_read |
                                                        std::filesystem::perms::owner_write);
        const auto install_x86 = [&] {
            return read_private_json(install_native_component(root, "x86", "own", x86_pins, true));
        };
        const auto x86_receipt = install_x86();
        check(x86_receipt.at("asset") == x86_pins.at("x86/own/x86_64").at("url") &&
                      !x86_receipt.contains("source") && x86_receipt.at("abi") == "x86_64" &&
                      x86_receipt.at("sha256") == x86_sha && install_x86() == x86_receipt,
              "an x86_64 component installs its pinned asset from the validated cache");
        const auto list = root / local_asset_list;
        ensure_private_directory(root / "profiles");
        ensure_private_directory(root / "src/app");
        ensure_private_directory(list.parent_path());
        std::ofstream(list) << private_sha << "  private-direct/libown.so\n";
        {
            LocalAssetUse assets(root);
            auto selected = install_x86();
            assets.save(selected);
            check(!selected.contains("unpublished_assets"), "unlisted ABI recorded");
        }
        std::ofstream(list, std::ios::app) << x86_sha << "  x86-compiler/libown.so\n";
        {
            LocalAssetUse assets(root);
            auto selected = install_x86();
            assets.save(selected);
            check(selected.at("unpublished_assets") == Json::array({x86_sha}),
                  "unused ABI recorded or selected ABI missing");
        }
        {
            LocalAssetUse rejected_assets(root);
            auto wrong_consumer = x86_definition;
            wrong_consumer["abi"] = "arm64-v8a";
            write_private_json(x86_component / "component.json", wrong_consumer);
            bool mismatch = false;
            try {
                // The x86_64 bytes pinned under the ARM64 key of the component.
                (void)install_native_component(
                        root, "x86", "own",
                        {{"x86/own",
                          {{"sha256", x86_sha},
                           {"url", "https://example.invalid/x86-own-libown.so"}}}},
                        true);
            } catch (const VoyemuError &error) {
                mismatch = std::string_view(error.what()).starts_with("COMPONENT_ELF:");
            }

            check(mismatch, "cached x86 DSO rejected for ARM consumer");
            write_private_json(x86_component / "component.json", x86_definition);
            std::ofstream(x86_cache, std::ios::app) << "corrupt";
            bool corrupt = false;
            try {
                (void)install_x86();
            } catch (const VoyemuError &error) {
                corrupt = error.code() == "COMPONENT_PIN";
            }

            Json rejected = Json::object();
            rejected_assets.save(rejected);
            check(corrupt && rejected.empty(), "rejected native component recorded");
        }
        // An x86_64 output has its own pin; an ARM64 pin never supplies it.
        bool arm_pin_for_x86 = false;
        try {
            (void)install_native_component(
                    root, "x86", "own",
                    {{"x86/own",
                      {{"sha256", x86_sha}, {"url", "https://example.invalid/x86-own-libown.so"}}}},
                    true);
        } catch (const VoyemuError &error) {
            arm_pin_for_x86 = error.code() == "COMPONENT_PIN";
        }

        check(arm_pin_for_x86 && native_component_pin("p", "own", "arm64-v8a") == "p/own" &&
                      native_component_pin("p", "own", "x86_64") == "p/own/x86_64",
              "native component pins are keyed by output ABI");
        // Only a shared library of an ARM64 process crosses the guest ABI, through Native Bridge.
        const auto abi_rejected = [](const Json &definition, std::string_view guest) {
            try {
                (void)native_component_abi(definition, guest);
            } catch (const VoyemuError &error) {
                return error.code() == "COMPONENT_RECIPE";
            }

            return false;
        };
        check(native_component_abi(Json::object(), "x86_64") == "x86_64" &&
                      native_component_abi({{"abi", "arm64-v8a"}}, "x86_64") == "arm64-v8a" &&
                      abi_rejected({{"abi", "arm64-v8a"}, {"outputType", "executable"}},
                                   "x86_64") &&
                      abi_rejected({{"abi", "x86_64"}}, "arm64-v8a") &&
                      abi_rejected({{"abi", "armeabi-v7a"}}, "armeabi-v7a"),
              "native component ABI follows the guest and Native Bridge");
        // The recipe stops at a component that names a pin of its own.
        const auto reuse_component = root / "profiles/reuse/components/own";
        ensure_private_directory(reuse_component / "src");
        auto reuse = local;
        reuse["pin"] = "private/own";
        write_private_json(reuse_component / "component.json", reuse);
        std::filesystem::copy_file(component / "src/own.c", reuse_component / "src/own.c");
        write_private_json(root / "profiles/reuse/profile.json",
                           {{"components", {{"own", "components/own"}}}});
        bool alias_rejected = false;
        try {
            (void)build_native_component_recipe(root, compiler, pin, root / "alias-export", true);
        } catch (const VoyemuError &error) {
            alias_rejected = error.code() == "COMPONENT_PIN";
        }

        check(alias_rejected, "the recipe rejects a pin alias");
        std::filesystem::remove_all(root / "profiles/reuse");
        const auto exported = build_native_component_recipe(root, compiler, pin,
                                                            root / "public-export", true);
        check(exported.size() == 1 && exported.contains("p/own") &&
                      !std::filesystem::exists(root / "public-export/private-own-libown.so"),
              "public native assets exclude local profiles without excluding published components");
        // A profile with build targets of two guest ABIs publishes one asset per output ABI.
        std::filesystem::copy_file(x86_component / "src/fixture.elf",
                                   component / "src/fixture-x86.elf");
        const auto catalog_path = root / "profiles/p/profile.json";
        ensure_private_directory(root / "profiles/common/android-bases");
        write_private_json(
                root / "profiles/common/android-bases/sdk.json",
                {{"package", "system-images;android-30;default;x86_64"}, {"clean_base", true}});
        Json catalog = {
                {"id", "p"},
                {"android", {{"package", "system-images;android-30;default;arm64-v8a"}}},
                {"components", {{"own", "components/own"}}},
                {"install", Json::array()},
                {"recipe", {{"components", Json::object()}}},
                {"targets",
                 {{"arm", {{"guestAbi", "arm64-v8a"}, {"preparation", "sdk"}}},
                  {"x86",
                   {{"guestAbi", "x86_64"}, {"preparation", "sdk"}, {"androidBase", "sdk"}}}}}};
        write_private_json(catalog_path, catalog);
        const auto targeted = build_native_component_recipe(root, compiler, pin,
                                                            root / "targeted-export", true);
        check(targeted.size() == 2 && targeted.at("p/own").at("asset") == "p-own-libown.so" &&
                      targeted.at("p/own/x86_64") ==
                              Json{{"asset", "p-own-x86_64-libown.so"}, {"sha256", x86_sha}} &&
                      std::filesystem::exists(root / "targeted-export/p-own-x86_64-libown.so"),
              "public native assets include each output ABI of the build targets");
        catalog["targets"]["x86"]["recipe"]["components"]["own"] = nullptr;
        write_private_json(catalog_path, catalog);
        const auto arm_only = build_native_component_recipe(root, compiler, pin,
                                                            root / "arm-only-export", true);
        check(arm_only.size() == 1 && arm_only.contains("p/own"),
              "public native assets skip components removed by the selected target recipe");

        const auto shared_component = component.parent_path() / "shared";
        const auto alternate_component = component.parent_path() / "alternate";
        std::filesystem::copy(component, shared_component,
                              std::filesystem::copy_options::recursive);
        std::filesystem::copy(x86_component, alternate_component,
                              std::filesystem::copy_options::recursive);
        auto shared_definition = local;
        shared_definition["abi"] = "arm64-v8a";
        write_private_json(shared_component / "component.json", shared_definition);
        auto alternate_definition = x86_definition;
        alternate_definition["output"] = "libalternate.so";
        write_private_json(alternate_component / "component.json", alternate_definition);
        catalog["components"]["removed"] = "components/own";
        catalog["recipe"]["components"] = {{"removed", nullptr}, {"shared", "components/shared"}};
        catalog["targets"]["x86"]["recipe"]["components"] = {
                {"own", "components/alternate"}, {"target-only", "components/alternate"}};
        write_private_json(catalog_path, catalog);
        const auto overlay = build_native_component_recipe(root, compiler, pin,
                                                           root / "overlay-export", true);
        check(overlay ==
                      Json{{"p/own", {{"asset", "p-own-libown.so"}, {"sha256", private_sha}}},
                           {"p/shared", {{"asset", "p-shared-libown.so"}, {"sha256", private_sha}}},
                           {"p/own/x86_64",
                            {{"asset", "p-own-x86_64-libalternate.so"}, {"sha256", x86_sha}}},
                           {"p/target-only/x86_64",
                            {{"asset", "p-target-only-x86_64-libalternate.so"},
                             {"sha256", x86_sha}}}},
              "public native assets follow shared and selected target component overlays");
        const auto alternate_asset = overlay.at("p/own/x86_64").at("asset").get<std::string>();
        std::filesystem::copy_file(root / "overlay-export" / alternate_asset, x86_cache,
                                   std::filesystem::copy_options::overwrite_existing);
        std::filesystem::permissions(x86_cache, std::filesystem::perms::owner_read |
                                                        std::filesystem::perms::owner_write);
        const Json overlay_pins{
                {"p/own/x86_64",
                 {{"sha256", x86_sha}, {"url", "https://example.invalid/" + alternate_asset}}}};
        const auto alternate_receipt = read_private_json(install_native_component(
                root, "p", "own", overlay_pins, true, {}, "x86_64", "x86"));
        check(alternate_receipt.at("output") == "libalternate.so" &&
                      alternate_receipt.at("abi") == "x86_64",
              "native installation uses the selected target's component path and ABI");

        catalog["targets"]["other-x86"] = catalog["targets"]["x86"];
        catalog["targets"]["other-x86"]["recipe"]["components"]["own"] = "components/own";
        write_private_json(catalog_path, catalog);
        bool conflicting_sources = false;
        try {
            (void)build_native_component_recipe(root, compiler, pin, root / "conflicting-export",
                                                true);
        } catch (const VoyemuError &error) {
            conflicting_sources = error.code() == "COMPONENT_PIN";
        }

        check(conflicting_sources, "different sources cannot claim the same component ABI pin");
        std::cout
                << "native component recipe, output confinement, materialization and guest library guards passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

#include "android_java.hpp"
#include "e2fs_helper.hpp"
#include "java_runtime.hpp"
#include "java_toolchain.hpp"
#include "native_component.hpp"
#include "profile_catalog.hpp"
#include "qnx_guest_build.hpp"
#include "qnx_host_windows_cache.hpp"
#include <fstream>
#include <iostream>
#include <set>
using namespace voyemu;
namespace {
namespace fs = std::filesystem;

void need(bool yes) {
    if (!yes) {
        throw VoyemuError("ASSET_CANDIDATE", "candidate verification failed");
    }
}

void check_native(const fs::path &root, const Json &pins) {
    std::set<std::pair<std::string, std::string>> components;

    for (const auto &entry : pins.items()) {
        const auto &key = entry.key();
        const auto slash = key.find('/');
        components.emplace(key.substr(0, slash),
                           key.substr(slash + 1, key.find('/', slash + 1) - slash - 1));
    }

    std::set<std::string> installed;

    for (const auto &[profile, id] : components) {
        const auto definition = read_private_json(root / "profiles" / profile / "profile.json",
                                                  4 << 20);
        const auto targets = definition.value("targets", Json{{"", nullptr}});

        for (const auto &target : targets.items()) {
            const auto effective = authoring_profile(root, profile, target.key());

            if (!effective.at("components").contains(id)) {
                continue;
            }

            const auto receipt = install_native_component(root, profile, id, pins, true, {}, {},
                                                          target.key());
            const auto data = read_private_json(receipt);
            const auto key = native_component_pin(profile, id, data.at("abi").get<std::string>());
            need(data.at("sha256") == pins.at(key).at("sha256") &&
                 sha256_file(receipt.parent_path() / data.at("output").get<std::string>()) ==
                         data.at("sha256").get<std::string>());
            installed.insert(key);
        }
    }

    need(installed.size() == pins.size());
}

void install(const fs::path &root, const std::string &kind, const Json &pins) {
    if (kind == "android-java") {
        install_android_java(root, pins.at("androidJava"), true, 0, {});
    } else if (kind == "java-helper") {
        install_java_helper(root, pins.at("javaHelper"), true, 0, {});
    } else if (kind == "java-runtime") {
        std::cout << install_java_runtime(root, pins.at("javaRuntime"), true, 0).string() << '\n';
    } else if (kind == "e2fs-helpers") {
        const auto &helpers = pins.at("e2fsprogs").at("helpers");

        for (const auto &helper : helpers.at(e2fs_helper_host()).items()) {
            install_e2fs_helper(root, helpers, helper.key(), true, 0);
        }
    } else if (kind == "qnx-guest") {
        for (const auto &spec : qnx_adapter_registry) {
            install_qnx_guest_modules(root, spec.adapter,
                                      pins.at("qnxGuestModules").at(std::string(spec.modules)),
                                      true);
        }
    } else if (kind == "qnx-host-windows-x64") {
        const auto engine = read_private_json(root / "src/app/qnx-host.json", 4 << 20);
        install_cached_windows_qnx_host(root, engine.at("windows_file_backend"), 0,
                                        pins.at("qnxEngines").at("windows_file_backend"), true);
    } else if (kind == "android-native") {
        check_native(root, pins.at("androidNativeComponents"));
    } else {
        need(kind.starts_with("kernel-") || kind == "uncrustify" || kind == "qnx-host-linux-x64" ||
             kind == "qnx-host-macos-arm64");
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        need(argc == 4);
        const auto root = fs::canonical(argv[1]), input = fs::canonical(argv[3]);
        const std::string kind = argv[2];
        const auto pins = read_private_json(root / "src/app/toolchain.json", 16 << 20);
        const auto selected = read_private_json(input.parent_path() / "selected.json", 4 << 20);
        need(!selected.empty());
        const auto cache = pinned_asset_cache(root);
        need(!fs::exists(cache));
        ensure_private_directory(cache);
        const auto native = root / ".local/toolchains/downloads/android-native";

        if (kind == "android-native") {
            need(!fs::exists(native));
            ensure_private_directory(native);
        }

        for (const auto &entry : selected) {
            const auto url = entry.at("url").get<std::string>(),
                       sha = entry.at("sha256").get<std::string>();
            const auto file = input / url.substr(url.rfind('/') + 1);
            need(sha256_file(file) == sha);
            const auto blob = cache / (sha + ".blob");
            const DownloadPin pin{url, sha, 1ULL << 30};

            if (!fs::exists(blob)) {
                std::ofstream(blob) << "corrupt";
                bool rejected = false;
                try {
                    install_pinned_asset(root, pin, true, 0);
                } catch (const VoyemuError &) {
                    rejected = true;
                }

                need(rejected);
                fs::copy_file(file, blob, fs::copy_options::overwrite_existing);

                if (kind == "android-native") {
                    fs::copy_file(file, native / blob.filename());
                }
            }

            for (int i = 0; i < 2; ++i) {
                need(sha256_file(install_pinned_asset(root, pin, true, 0)) == sha);
            }
        }

        for (int i = 0; i < 2; ++i) {
            install(root, kind, pins);
        }

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}

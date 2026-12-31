#include "android_java.hpp"
#include "e2fs_helper.hpp"
#include "java_runtime.hpp"
#include "java_toolchain.hpp"
#include "native_component.hpp"
#include "pinned_asset.hpp"
#include "profile_catalog.hpp"
#include "qnx_guest_build.hpp"
#include "qnx_host_windows_cache.hpp"
#include <fstream>
#include <iostream>
#include <map>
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

// Only the two SDK dependencies are absent from the helper ZIP. Validate
// both inputs before publishing either in this fresh private job. A prior
// flat cache hit must never substitute for a missing or corrupt mount.
void mounted_sdk(const fs::path &root, const Json &pins) {
    need(pins.at("sdk").at("buildTools") == "36.1.0");
    const auto tools = pinned_asset_cache(root);
    const auto libraries = read_private_json(root / "src/prepare/toolchain.json", 256 << 10);
    std::map<std::string, std::string> members;

    for (const std::string name : {"d8", "apksigner"}) {
        const auto &spec = libraries.at("libraries").at(name);
        const auto sha = spec.at("sha256").get<std::string>();
        const auto file = tools / "java-sdk/build-tools/36.1.0/lib" / (name + ".jar");
        need(spec.at("version") == "build-tools-36.1.0" &&
             spec.at("file") == file.lexically_relative(root).generic_string() &&
             fs::canonical(file) == file && fs::hard_link_count(file) == 1 &&
             java_toolchain_input_sha256(file, 64ULL << 20) == sha);
        const auto size = fs::file_size(file);
        need(size > 0 && size <= (64ULL << 20));
        std::string bytes(size, '\0');
        std::ifstream input(file, std::ios::binary);
        need(input.read(bytes.data(), static_cast<std::streamsize>(size)) &&
             input.peek() == std::char_traits<char>::eof() && sha256_bytes(bytes) == sha);
        members.emplace(sha, std::move(bytes));
    }

    for (const auto &[sha, bytes] : members) {
        publish_tool_bytes(root, tool_file(root, sha, ToolFile::jar), bytes, sha);
    }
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
        need(argc == 4 || (argc == 5 && std::string_view(argv[4]) == "--mounted-sdk"));
        const auto root = fs::canonical(argv[1]), input = fs::canonical(argv[3]);
        const std::string kind = argv[2];
        const auto pins = read_private_json(root / "src/app/toolchain.json", 16 << 20);
        const auto selected = read_private_json(input.parent_path() / "selected.json", 4 << 20);
        need(!selected.empty());
        const bool android = kind == "android-native" || kind == "android-java";
        const auto role = kind == "qnx-guest"      ? ToolFile::module
                          : kind == "e2fs-helpers" ? ToolFile::e2fs
                                                   : ToolFile::archive;
        const auto cache = pinned_asset_cache(root);
        need(!fs::exists(root / ".local/toolchains/downloads/assets"));

        if (argc == 5) {
            need(kind == "java-helper" && input == root / ".local/work/java-helper/asset");
            mounted_sdk(root, pins);
        }

        ensure_private_directory(cache);

        for (const auto &entry : selected) {
            const auto url = entry.at("url").get<std::string>(),
                       sha = entry.at("sha256").get<std::string>();
            const auto file = input / url.substr(url.rfind('/') + 1);
            need(sha256_file(file) == sha);
            const auto output = kind == "android-native" ? "candidate" : "";
            const auto blob = android ? android_asset_path(root, sha, output)
                                      : tool_file(root, sha, role);
            const DownloadPin pin{url, sha, 1ULL << 30};

            const auto verify = [&] {
                return android ? selected_android_asset(root, sha, output)
                               : install_pinned_asset(root, pin, true, 0, {}, role);
            };

            if (!fs::exists(blob)) {
                std::ofstream(blob) << "corrupt";
                bool rejected = false;
                try {
                    verify();
                } catch (const VoyemuError &) {
                    rejected = true;
                }

                need(rejected);
                fs::copy_file(file, blob, fs::copy_options::overwrite_existing);

                if (role == ToolFile::e2fs) {
                    fs::permissions(blob, fs::perms::owner_all);
                } else if (android) {
                    fs::permissions(blob, fs::perms::owner_read | fs::perms::owner_write);
                }
            }

            for (int i = 0; i < 2; ++i) {
                need(sha256_file(verify()) == sha);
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

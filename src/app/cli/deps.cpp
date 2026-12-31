#include "deps.hpp"
#include "check.hpp"
#include "deps_metadata.hpp"
#include "deps_replace.hpp"
#include "error.hpp"
#include "native_ndk_inventory.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "quickboot.hpp"
#include "sdk_archive.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>
namespace voyemu {
namespace {
std::string text_file(const std::filesystem::path &file, std::size_t maximum) {
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) ||
        std::filesystem::hard_link_count(file) != 1 || std::filesystem::file_size(file) > maximum) {
        throw VoyemuError("DEPS_FILE", "ordinary bounded metadata required");
    }

    std::ifstream stream(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(stream)), {});

    if (!stream.eof() && stream.fail()) {
        throw VoyemuError("DEPS_READ", "metadata read failed");
    }

    if (text.size() > maximum) {
        throw VoyemuError("DEPS_BOUND", "metadata grew");
    }

    return text;
}

std::map<std::string, std::string> properties(const std::string &text) {
    auto trim = [](std::string value) {
        const auto first = value.find_first_not_of(" \t\r");

        if (first == std::string::npos) {
            return std::string{};
        }

        return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
    };
    std::map<std::string, std::string> result;
    std::istringstream stream(text);
    std::string line;

    while (std::getline(stream, line)) {
        line = trim(line);

        if (line.empty() || line.starts_with('#')) {
            continue;
        }

        const auto at = line.find('=');

        if (at == std::string::npos) {
            continue;
        }

        const auto key = trim(line.substr(0, at)), value = trim(line.substr(at + 1));

        if (!result.emplace(key, value).second) {
            throw VoyemuError("DEPS_META", "duplicate metadata property");
        }
    }

    return result;
}

void verify_component(const std::filesystem::path &root, const NativeDependency &component,
                      bool prepare_permissions = true) {
    const auto values = properties(text_file(root / "source.properties", 65536));

    if (!values.contains("Pkg.Revision") || values.at("Pkg.Revision") != component.revision) {
        throw VoyemuError("DEPS_VERSION",
                          "component revision differs from pinned metadata: " + component.target);
    }

    for (const auto &relative : component.executables) {
        const auto file = root / relative;

        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) ||
            std::filesystem::hard_link_count(file) != 1 || std::filesystem::file_size(file) < 4) {
            throw VoyemuError("DEPS_EXECUTABLE", "native binary missing: " + relative);
        }

        std::ifstream stream(file, std::ios::binary);
        unsigned char magic[4]{};
        stream.read(reinterpret_cast<char *>(magic), 4);
        const bool pe = magic[0] == 'M' && magic[1] == 'Z';
        const bool macho =
                (magic[0] == 0xcf && magic[1] == 0xfa && magic[2] == 0xed && magic[3] == 0xfe) ||
                (magic[0] == 0xce && magic[1] == 0xfa && magic[2] == 0xed && magic[3] == 0xfe) ||
                (magic[0] == 0xca && magic[1] == 0xfe && magic[2] == 0xba && magic[3] == 0xbe) ||
                (magic[0] == 0xca && magic[1] == 0xfe && magic[2] == 0xba && magic[3] == 0xbf);
        const bool elf = magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
        const auto format = pe ? "PE" : macho ? "Mach-O" : elf ? "ELF" : "";

        if (format != os::executable_format) {
            throw VoyemuError("DEPS_EXECUTABLE",
                              std::string(os::executable_format) + " executable required");
        }

        if (prepare_permissions) {
            std::filesystem::permissions(file,
                                         std::filesystem::perms::owner_exec |
                                                 std::filesystem::perms::group_exec |
                                                 std::filesystem::perms::others_exec,
                                         std::filesystem::perm_options::add);
        }

        if (!os::has_execute_permission(file)) {
            throw VoyemuError("DEPS_EXECUTABLE", "native binary is not executable: " + relative);
        }
    }
}

// SDK tools of other programs that find the shared SDK write this descriptor of the installed
// platform-tools; each version of them names a different set of schemas. Only a descriptor of
// exactly the installed revision is accepted; the payload pins stay exact.
void verify_generated_platform_tools_metadata(const std::filesystem::path &root,
                                              const std::filesystem::path &file) {
    const auto epoch = cache_file_identity(file);
    const auto text = text_file(file, 4096);

    verify_owner_controlled_metadata(file);
    const auto values = properties(text_file(root / "platform-tools/source.properties", 65536));
    static const std::regex descriptor(
            R"re(<\?xml version="1\.0" encoding="UTF-8" standalone="yes"\?>)re"
            R"re(<ns2:repository( xmlns:ns[0-9]{1,2}="http://schemas\.android\.com/[a-z0-9/-]{1,64}"){1,32}>)re"
            R"re(<license id="(license-[0-9A-F]{8})" type="text"/>)re"
            R"re(<localPackage path="platform-tools" obsolete="false">)re"
            R"re(<type-details xmlns:xsi="http://www\.w3\.org/2001/XMLSchema-instance" )re"
            R"re(xsi:type="ns[0-9]{1,2}:genericDetailsType"/>)re"
            R"re(<revision><major>([0-9]{1,4})</major><minor>([0-9]{1,4})</minor>)re"
            R"re(<micro>([0-9]{1,4})</micro></revision>)re"
            R"re(<display-name>Android SDK Platform-Tools ([0-9]{1,4})</display-name>)re"
            R"re(<uses-license ref="(license-[0-9A-F]{8})"/></localPackage></ns2:repository>)re");
    std::smatch match;

    if (!values.contains("Pkg.Revision") || !std::regex_match(text, match, descriptor) ||
        match[2] != match[7] || match[3] != match[6] ||
        match[3].str() + "." + match[4].str() + "." + match[5].str() != values.at("Pkg.Revision")) {
        throw VoyemuError("DEPS_METADATA", "unrecognized generated platform-tools metadata");
    }

    if (cache_file_identity(file) != epoch) {
        throw VoyemuError("DEPS_CHANGED", "generated SDK metadata changed during validation");
    }
}

Json tree_manifest(const std::filesystem::path &root, bool sdk_metadata = true,
                   const std::filesystem::path &separate_ndk = {}, bool fresh = false) {
    Json files = Json::array();
    const auto egl = "emulator/lib64/gles_angle/libEGL" + std::string(os::shared_library_suffix);
    const auto gles = "emulator/lib64/gles_angle/libGLESv2" +
                      std::string(os::shared_library_suffix);

    for (std::filesystem::recursive_directory_iterator it(root), end; it != end; ++it) {
        const auto &item = *it;
        const auto status = item.symlink_status();

        if (std::filesystem::is_symlink(status) || os::reparse_point(item.path()) ||
            (!std::filesystem::is_regular_file(status) && !std::filesystem::is_directory(status))) {
            throw VoyemuError("DEPS_TREE", "ordinary installed payload required");
        }

        if (!separate_ndk.empty() && item.path().parent_path() == separate_ndk.parent_path()) {
            if (item.path() != separate_ndk || !std::filesystem::is_directory(status)) {
                throw VoyemuError("DEPS_NDK_AUDIT", "unexpected entry in SDK ndk directory");
            }

            const auto &pin = native_ndk_archive();
            const auto inventory = inspect_external_ndk_inventory(item.path(), pin.at("sha256"),
                                                                  pin.at("archive_bytes"));

            if (sha256_bytes(inventory.dump()) != pin.at("inventory_sha256").get<std::string>()) {
                throw VoyemuError("DEPS_NDK_AUDIT", "NDK differs from pinned upstream inventory");
            }

            it.disable_recursion_pending();
            continue;
        }

        if (!std::filesystem::is_regular_file(status)) {
            continue;
        }

        const auto relative = item.path().lexically_relative(root).generic_string();

        if (sdk_metadata && (relative == "native-deps.json" || relative == ".owner.json")) {
            continue;
        }

        if (sdk_metadata && relative == "platform-tools/package.xml") {
            verify_generated_platform_tools_metadata(root, item.path());
            continue;
        }

        const bool angle = relative == egl || relative == gles;

        if (angle && fresh && !os::host_windows) {
            // Extraction honors umask. Close shared writes only in our new private stage.
            if (!os::state_stamp(item.path())) {
                throw VoyemuError("DEPS_TREE", "ordinary staged ANGLE library required");
            }

            std::filesystem::permissions(item.path(),
                                         std::filesystem::perms::group_write |
                                                 std::filesystem::perms::others_write,
                                         std::filesystem::perm_options::remove |
                                                 std::filesystem::perm_options::nofollow);
        }

        const auto before = cache_file_identity(item.path());

        if (angle) {
            (void)checked_tool_stamp(item.path(), ToolMode::sdk_library);
        }

        const auto hash = sha256_file(item.path());

        if (cache_file_identity(item.path()) != before) {
            throw VoyemuError("DEPS_CHANGED", "installed bytes changed during hashing");
        }

        files.push_back({{"path", relative}, {"bytes", item.file_size()}, {"sha256", hash}});
    }

    std::sort(files.begin(), files.end(), [](const Json &a, const Json &b) {
        return a.at("path").get<std::string>() < b.at("path").get<std::string>();
    });

    return files;
}
} // namespace

std::string native_dependency_host() {
    if (os::dependency_host.empty()) {
        throw VoyemuError("DEPS_HOST", "macOS, Windows x64 or Linux x64 required");
    }

    return std::string(os::dependency_host);
}

namespace {
// The sdk.archives pins of a pinned host such as "darwin/arm64".
const Json &native_archives(std::string_view host) {
    if (host != "darwin/arm64" && host != "darwin/x64" && host != "linux/x64" &&
        host != "win32/x64") {
        throw VoyemuError("DEPS_HOST", "pinned host required");
    }

    return embedded_toolchain_manifest()
            .at("sdk")
            .at("archives")
            .at(std::string(host.substr(0, host.find('/'))));
}

DownloadPin native_pin(const Json &value, const std::string &product, const Json &version) {
    return DownloadPin{value.at("url").get<std::string>(), value.at("sha256").get<std::string>(),
                       3ULL << 30, DownloadEncoding::raw,
                       product + " " + version.get<std::string>()};
}
} // namespace

std::vector<NativeDependency> native_dependencies(std::string_view host) {
    const auto &pins = native_archives(host);
    const auto &sdk = embedded_toolchain_manifest().at("sdk");
    const auto &emulator =
            pins.contains("emulatorByArch")
                    ? pins.at("emulatorByArch").at(std::string(host.substr(host.find('/') + 1)))
                    : pins.at("emulator");
    const std::string suffix = host == "win32/x64" ? ".exe" : "";

    return {{"platform-tools",
             sdk.at("platformTools"),
             native_pin(pins.at("platformTools"), "Android SDK Platform-Tools",
                        sdk.at("platformTools")),
             {"adb" + suffix}},
            {"emulator",
             sdk.at("emulator"),
             native_pin(emulator, "Android Emulator", sdk.at("emulator")),
             {"emulator" + suffix, "qemu-img" + suffix}},
            {"build-tools/" + sdk.at("buildTools").get<std::string>(),
             sdk.at("buildTools"),
             native_pin(pins.at("buildTools"), "Android SDK Build-Tools", sdk.at("buildTools")),
             {"aapt2" + suffix, "zipalign" + suffix}}};
}

std::vector<NativeDependency> retired_native_dependencies(std::string_view host) {
    const auto &pins = native_archives(host);
    const auto &native = embedded_toolchain_manifest().at("native");
    const std::string suffix = host == "win32/x64" ? ".exe" : "";
    // The NDK prebuilt directory of each pinned host; Apple Silicon runs the x86_64 NDK.
    const auto ndk_host = host == "win32/x64"   ? "windows-x86_64"
                          : host == "linux/x64" ? "linux-x86_64"
                                                : "darwin-x86_64";

    return {{"ndk/" + native.at("ndk").get<std::string>(),
             native.at("ndk"),
             native_pin(pins.at("ndk"), "Android NDK", native.at("ndk")),
             {"toolchains/llvm/prebuilt/" + std::string(ndk_host) + "/bin/clang" + suffix}},
            {"cmake/" + native.at("cmake").get<std::string>(),
             native.at("cmake"),
             native_pin(pins.at("cmake"), "CMake", native.at("cmake")),
             {"bin/cmake" + suffix, "bin/ninja" + suffix}}};
}

std::vector<NativeDependency> native_runtime_dependencies(std::string_view host) {
    auto components = native_dependencies(host);

    components.resize(2);

    return components;
}

Json verify_native_runtime_dependencies(const std::filesystem::path &sdk, const Json &binding,
                                        const std::vector<NativeDependency> &supplied,
                                        RuntimeSdkUse use) {
    auto need = [](bool value, const char *reason) {
        if (!value) {
            throw VoyemuError("DEPS_RUNTIME", reason);
        }
    };
    auto digest = [](const Json &value) {
        return value.is_string() && sha256_text(value.get_ref<const std::string &>());
    };
    auto ordinary = [&](const std::filesystem::path &path) {
        need(path.is_absolute() && path.lexically_normal() == path &&
                     std::filesystem::canonical(path) == path,
             "canonical runtime input required");

        for (const auto &at : os::ancestors(path)) {
            need(!std::filesystem::is_symlink(std::filesystem::symlink_status(at)),
                 "linked runtime path rejected");
            need(!os::reparse_point(at), "reparse runtime path rejected");
        }
    };

    ordinary(sdk);
    need(std::filesystem::is_directory(sdk), "ordinary SDK directory required");
    need(binding.is_object() && binding.size() == 4 && binding.at("schema") == 1 &&
                 binding.at("host") == native_dependency_host() &&
                 binding.at("sdk_root") == sdk.string() && binding.at("components").is_array() &&
                 binding.at("components").size() == 2,
         "exact runtime SDK binding required");
    const auto expected = supplied.empty() ? native_runtime_dependencies(native_dependency_host())
                                           : supplied;
    need(expected.size() == 2, "two runtime components required");
    std::map<std::string, NativeDependency> recipes;

    for (const auto &component : expected) {
        need((component.target == "emulator" || component.target == "platform-tools") &&
                     recipes.emplace(component.target, component).second,
             "runtime component recipe differs");
    }

    Json pins = Json::object(), receipts = Json::array();
    std::set<std::string> components;
    std::uint64_t total = 0;

    for (const auto &item : binding.at("components")) {
        need(item.is_object() && item.size() == 4, "exact component binding required");
        const auto target = item.at("target").get<std::string>();
        need(recipes.contains(target) && components.insert(target).second,
             "unknown or duplicate runtime component");

        if (target == "platform-tools" && use == RuntimeSdkUse::launch) {
            continue;
        }

        const auto &recipe = recipes.at(target);
        const std::filesystem::path archive = item.at("archive").get<std::string>(),
                                    receipt = item.at("receipt").get<std::string>();
        // Archives are immutable public inputs, may live outside the runtime root.
        need(archive.is_absolute() && std::filesystem::canonical(archive) == archive &&
                     std::filesystem::is_regular_file(std::filesystem::symlink_status(archive)) &&
                     std::filesystem::hard_link_count(archive) == 1 &&
                     std::filesystem::file_size(archive) <= (3ULL << 30),
             "ordinary bounded pinned archive required");
        const auto archive_identity = cache_file_identity(archive);
        need(sha256_file(archive) == recipe.pin.sha256, "archive differs from source pin");
        ordinary(receipt);
        need(std::filesystem::is_regular_file(receipt) &&
                     std::filesystem::hard_link_count(receipt) == 1 &&
                     std::filesystem::file_size(receipt) <= (2ULL << 20) &&
                     digest(item.at("receipt_sha256")),
             "bounded pinned preparation receipt required");
        const auto receipt_identity = cache_file_identity(receipt);
        need(sha256_file(receipt) == item.at("receipt_sha256").get<std::string>(),
             "preparation receipt pin differs");
        const auto audit = read_private_json(receipt, 2 << 20);
        need(audit.is_object() && audit.size() == 7 && audit.at("schema") == 1 &&
                     audit.at("kind") == "audited-native-sdk-component" &&
                     audit.at("archive_sha256") == recipe.pin.sha256 &&
                     audit.at("archive_bytes") == std::filesystem::file_size(archive) &&
                     audit.at("copied_bytes") == 0 && audit.at("files").is_array() &&
                     !audit.at("files").empty() && audit.at("files").size() <= 10000,
             "preparation audit identity differs");
        const auto directory = sdk / target;
        ordinary(directory);
        std::map<std::string, Json> identities;
        std::set<std::string> audited_paths;
        std::uint64_t component_bytes = 0, audited_bytes = 0;

        for (const auto &entry : audit.at("files")) {
            need(entry.is_object() && entry.size() == 3 && digest(entry.at("sha256")) &&
                         entry.at("bytes").is_number_unsigned(),
                 "exact audited file pin required");
            const auto relative = std::filesystem::path(entry.at("path").get<std::string>());
            need(!relative.empty() && !relative.is_absolute() &&
                         relative == relative.lexically_normal(),
                 "relative audited file required");

            for (const auto &part : relative) {
                need(part != ".." && part != ".", "foreign audited file rejected");
            }

            const auto key = relative.generic_string();
            need(audited_paths.insert(key).second, "duplicate audited file");
            const auto size = entry.at("bytes").get<std::uint64_t>();
            need(size <= (512ULL << 20) && size <= (8ULL << 30) - audited_bytes,
                 "audited file extent differs");
            audited_bytes += size;
            const auto file = std::filesystem::path(directory / relative).make_preferred();
            ordinary(file);
            need(std::filesystem::is_regular_file(file) &&
                         std::filesystem::hard_link_count(file) == 1 &&
                         std::filesystem::file_size(file) == size,
                 "audited file extent or alias differs");
            const auto identity = cache_file_identity(file);
            need(sha256_file(file) == entry.at("sha256").get<std::string>() &&
                         cache_file_identity(file) == identity,
                 "audited runtime bytes changed");
            identities.emplace(key, identity);
            pins[file.string()] = entry.at("sha256");
            component_bytes += size;
        }

        std::size_t count = 0;

        for (const auto &entry : std::filesystem::recursive_directory_iterator(directory)) {
            ordinary(entry.path());
            need(entry.is_regular_file() || entry.is_directory(),
                 "ordinary installed tree required");

            if (!entry.is_regular_file()) {
                continue;
            }

            const auto key = entry.path().lexically_relative(directory).generic_string();
            need(identities.contains(key) &&
                         cache_file_identity(entry.path()) == identities.at(key),
                 "extra or changed runtime file");
            ++count;
        }

        need(count == identities.size(), "audited runtime inventory differs");
        verify_component(directory, recipe, false);
        need(audit.at("bytes") == audited_bytes &&
                     cache_file_identity(receipt) == receipt_identity &&
                     sha256_file(receipt) == item.at("receipt_sha256").get<std::string>() &&
                     cache_file_identity(archive) == archive_identity &&
                     sha256_file(archive) == recipe.pin.sha256,
             "runtime audit changed during validation");
        total += component_bytes;
        receipts.push_back({{"target", target},
                            {"archive_sha256", recipe.pin.sha256},
                            {"receipt_sha256", item.at("receipt_sha256")}});
    }

    return {{"schema", 1},
            {"ready", true},
            {"host", native_dependency_host()},
            {"sdk_root", sdk.string()},
            {"scope", "native runtime SDK dependencies"},
            {"files", pins.size()},
            {"bytes", total},
            {"pins", pins},
            {"components", receipts},
            {"copied_bytes", 0}};
}

bool native_dependency_receipt_matches(const Json &receipt, std::string_view host,
                                       const std::vector<NativeDependency> &expected) {
    if (!receipt.is_object() || receipt.value("schema", 0) != 1 || !receipt.contains("host") ||
        receipt.at("host") != host || !receipt.contains("components") ||
        !receipt.at("components").is_array() ||
        receipt.at("components").size() != expected.size()) {
        return false;
    }

    std::map<std::string, const NativeDependency *> recipes;

    for (const auto &component : expected) {
        if (!recipes.emplace(component.target, &component).second) {
            return false;
        }
    }

    std::set<std::string> seen;

    for (const auto &item : receipt.at("components")) {
        if (!item.is_object() || !item.contains("target") || !item.at("target").is_string()) {
            return false;
        }

        const auto target = item.at("target").get<std::string>();

        if (!recipes.contains(target) || !seen.insert(target).second) {
            return false;
        }

        const auto &recipe = *recipes.at(target);

        if (!item.contains("revision") || item.at("revision") != recipe.revision ||
            !item.contains("archive_sha256") || item.at("archive_sha256") != recipe.pin.sha256) {
            return false;
        }
    }

    return true;
}

static Json sdk_receipt(const std::filesystem::path &sdk) {
    const auto path = sdk / "native-deps.json";
    const auto stamp = checked_tool_stamp(path, ToolMode::private_data);
    const auto receipt = read_private_json(path, 8 * 1024 * 1024);

    if (checked_tool_stamp(path, ToolMode::private_data) != stamp) {
        throw VoyemuError("DEPS_CHANGED", "SDK receipt changed");
    }

    return receipt;
}

Json verified_native_sdk_files(const std::filesystem::path &sdk) {
    for (const auto &at : os::ancestors(sdk)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at)) ||
            os::reparse_point(at)) {
            throw VoyemuError("DEPS_TREE", "linked SDK path rejected");
        }
    }

    const auto host = native_dependency_host();
    const auto components = native_dependencies(host);
    const auto receipt = sdk_receipt(sdk);
    auto installed_components = components;
    std::filesystem::path separate_ndk;

    // An SDK of an earlier launcher also holds the NDK and the CMake that its receipt names;
    // they stay verified with it until the SDK is reinstalled.
    for (const auto &retired : retired_native_dependencies(host)) {
        const auto &named = receipt.contains("components") && receipt.at("components").is_array()
                                    ? receipt.at("components")
                                    : Json::array();

        if (std::any_of(named.begin(), named.end(), [&](const Json &c) {
                return c.is_object() && c.value("target", std::string{}) == retired.target;
            })) {
            installed_components.push_back(retired);
        } else if (retired.target.starts_with("ndk/")) {
            // A developer NDK is not SDK-owned. Only this read-only check can separate it;
            // replacement still requires the full tree to belong to the SDK receipt.
            separate_ndk = sdk / retired.target;
        }
    }

    if (native_dependency_receipt_matches(receipt, host, installed_components)) {
        for (const auto &component : installed_components) {
            verify_component(sdk / component.target, component, false);
        }

        const auto files = tree_manifest(sdk, true, separate_ndk);

        if (files.size() != receipt.at("files").get<std::size_t>() ||
            sha256_bytes(files.dump()) != receipt.at("tree_sha256").get<std::string>()) {
            throw VoyemuError("DEPS_INSTALL", "installed payload differs from receipt");
        }

        return files;
    }

    return nullptr;
}

namespace sdk_replace {
using Path = std::filesystem::path;

static bool present(const Path &path) {
    return std::filesystem::exists(std::filesystem::symlink_status(path));
}

Json identity(const Path &directory) {
    const auto object = os::owned_file_object(directory, true).object;

    if (!object) {
        throw VoyemuError("DEPS_OUTPUT", "ordinary SDK directory required");
    }

    const auto receipt = sdk_receipt(directory);

    return {{"volume", object->volume},
            {"index", object->index},
            {"receipt", sha256_bytes(receipt.dump())}};
}

// A different recipe is not by itself permission to retire arbitrary files.
static void confirm(const Path &directory, const Json &expected) {
    if (identity(directory) != expected) {
        throw VoyemuError("DEPS_CHANGED", "SDK instance changed");
    }

    const auto receipt = sdk_receipt(directory);
    const auto files = tree_manifest(directory);

    if (!receipt.is_object() || !receipt.contains("schema") || receipt.at("schema") != 1 ||
        !receipt.contains("components") || !receipt.at("components").is_array() ||
        receipt.at("components").empty() || !receipt.contains("files") ||
        receipt.at("files") != files.size() || !receipt.contains("tree_sha256") ||
        receipt.at("tree_sha256") != sha256_bytes(files.dump()) ||
        identity(directory) != expected) {
        throw VoyemuError("DEPS_CHANGED", "SDK differs from its receipt");
    }
}

// The receipt covers payload bytes, not replacement objects or empty directories.
static std::string inventory(const Path &root) {
    Json entries = Json::object();

    for (const auto &item : std::filesystem::recursive_directory_iterator(root)) {
        const bool directory = std::filesystem::is_directory(item.symlink_status());
        const auto object = os::owned_file_object(item.path(), directory).object;

        if (!object) {
            throw VoyemuError("DEPS_CHANGED", "unexpected SDK entry");
        }

        const auto name = item.path().lexically_relative(root).generic_string();
        entries[name] = {directory, object->volume, object->index};

        if (!directory && (name == ".owner.json" || name == "platform-tools/package.xml")) {
            entries[name].push_back(sha256_file(item.path()));
        }
    }

    return sha256_bytes(entries.dump());
}

// The journal precedes either rename. No path is taken from disk, and a retry never
// guesses which directory to restore from a name or timestamp.
static std::string recover(const Path &sdk, const Move &move = move_exclusive,
                           const Json &expected = nullptr,
                           Cleanup cleanup = std::filesystem::remove_all,
                           const InstallationLocks *locks = nullptr) {
    const auto journal = sdk.parent_path() / "native-sdk.replace.json";
    const auto backup = sdk.parent_path() / "native-sdk.previous";

    if (expected.is_null() && !present(journal) && !present(backup)) {
        return {};
    }

    try {
        const auto record = read_private_json(journal);

        if (!expected.is_null() && record != expected) {
            throw VoyemuError("DEPS_CHANGED", "SDK replacement record changed");
        }

        const auto &old = record.at("old"), &next = record.at("next");

        if (record.at("schema") != 1 || old == next) {
            throw VoyemuError("DEPS_OUTPUT", "invalid SDK replacement record");
        }

        const auto confirm_previous = [&](const Path &path) {
            confirm(path, old);

            if (record.at("inventory") != inventory(path) || read_private_json(journal) != record) {
                throw VoyemuError("DEPS_CHANGED", "previous SDK entries changed");
            }
        };

        if (present(backup)) {
            if (!present(sdk)) {
                confirm_previous(backup);

                if (!move(backup, sdk)) {
                    throw VoyemuError("DEPS_OUTPUT", "cannot restore previous SDK");
                }

                confirm_previous(sdk);
            } else {
                // Only the exact, complete published stage commits the replacement.
                if (identity(sdk) != next || verified_native_sdk_files(sdk).is_null()) {
                    throw VoyemuError("DEPS_CHANGED", "unexpected published SDK");
                }

                try {
                    confirm_previous(backup);
                } catch (const std::exception &error) {
                    if (!expected.is_null() || identity(sdk) != next ||
                        read_private_json(journal) != record) {
                        throw;
                    }

                    return "SDK replacement pending; preserved " + backup.string() + " and " +
                           journal.string() + ": " + error.what();
                }

                // Never resume recursive removal by name after a process interruption.
                const auto retired = sdk.parent_path() / ("native-sdk.retired-" + random_token());

                if (identity(sdk) != next || read_private_json(journal) != record ||
                    identity(backup) != old || !move(backup, retired)) {
                    throw VoyemuError("DEPS_CHANGED", "SDK replacement changed");
                }

                if (identity(retired) != old || record.at("inventory") != inventory(retired) ||
                    identity(sdk) != next || read_private_json(journal) != record) {
                    throw VoyemuError("DEPS_CHANGED", "preserved detached SDK " + retired.string());
                }

                if (locks) {
                    locks->before_publish();
                }

                cleanup(retired);
            }
        } else {
            const auto current = identity(sdk);

            if (current == old) {
                confirm_previous(sdk);
            } else if (current != next || verified_native_sdk_files(sdk).is_null()) {
                throw VoyemuError("DEPS_CHANGED", "unexpected SDK destination");
            }
        }

        if (locks) {
            locks->before_publish();
        }

        if (read_private_json(journal) != record || !std::filesystem::remove(journal)) {
            throw VoyemuError("DEPS_CHANGED", "SDK replacement record changed");
        }
    } catch (const std::exception &error) {
        throw VoyemuError("DEPS_OUTPUT", "SDK recovery incomplete; check backup " +
                                                 backup.string() + ": " + error.what());
    }

    return {};
}

void publish(const Path &sdk, const Path &stage, const Json &expected, const Move &move,
             Cleanup cleanup, const InstallationLocks *locks) {
    const auto journal = sdk.parent_path() / "native-sdk.replace.json";
    const auto backup = sdk.parent_path() / "native-sdk.previous";
    const auto pending = stage / ".replace.json";
    const auto next = identity(stage);

    confirm(sdk, expected);
    const Json record = {
            {"schema", 1}, {"old", expected}, {"next", next}, {"inventory", inventory(sdk)}};
    write_private_json(pending, record);

    if (locks) {
        locks->before_publish();
    }

    if (present(backup) || !os::rename_exclusive(pending, journal)) {
        throw VoyemuError("DEPS_OUTPUT", "SDK replacement path occupied; check " + backup.string());
    }

    try {
        if (identity(sdk) != expected || !move(sdk, backup)) {
            throw VoyemuError("DEPS_OUTPUT", "cannot save previous SDK");
        }

        if (identity(backup) != expected || record.at("inventory") != inventory(backup) ||
            read_private_json(journal) != record || identity(stage) != next || !move(stage, sdk)) {
            throw VoyemuError("DEPS_OUTPUT", "cannot publish staged SDK");
        }
    } catch (...) {
        recover(sdk, move, record, cleanup, locks);
        throw;
    }

    recover(sdk, move, record, cleanup, locks);
}
} // namespace sdk_replace

Json install_native_dependencies(const std::filesystem::path &root, bool offline,
                                 std::uint64_t reserve, const InstallationLocks *held) {
    if (!root.is_absolute() || std::filesystem::canonical(root) != root) {
        throw VoyemuError("DEPS_ROOT", "ordinary canonical project root required");
    }

    const auto host = native_dependency_host();
    const auto components = native_dependencies(host);

    const auto manifest_pin = sha256_bytes(embedded_toolchain_manifest().dump());
    const auto sdk = root / ".local/toolchains/native-sdk";
    auto result = [&](bool cached, const Json &files) {
        return Json{{"schema", 1},
                    {"ready", true},
                    {"sdk_root", sdk.string()},
                    {"host", host},
                    {"cached", cached},
                    {"files", files.size()},
                    {"host_java_required", false},
                    {"host_node_required", false},
                    {"host_python_required", false},
                    {"scope", "native SDK dependencies"}};
    };

    const InstallationLocks lock(root, InstallationLocks::Scope::sdk, held);
    const auto move = [&](const auto &from, const auto &to) {
        lock.before_publish();

        return os::rename_exclusive(from, to);
    };
    const auto warning = sdk_replace::recover(sdk, move, nullptr, std::filesystem::remove_all,
                                              &lock);
    Json previous;

    if (sdk_replace::present(sdk)) {
        previous = sdk_replace::identity(sdk);
        const auto files = verified_native_sdk_files(sdk);

        if (!files.is_null()) {
            auto cached = result(true, files);

            if (!warning.empty()) {
                cached["warning"] = warning;
                progress::report("sdk_backup_retained");
            }

            lock.verify();

            return cached;
        }
    }

    if (!warning.empty()) {
        throw VoyemuError("DEPS_OUTPUT", warning);
    }

    const auto token = random_token();
    const auto staging = root / ".local/work/tmp" / ("native-sdk-" + token);
    ensure_private_directory(staging);
    struct Stage {
        std::filesystem::path path;
        std::string token;

        ~Stage() {
            try {
                if (read_private_json(path / ".owner.json").at("token") == token) {
                    std::filesystem::remove_all(path);
                }
            } catch (...) { /* Ignored: cleanup of owned temporary state is best-effort. */
            }
        }
    } stage_guard{staging, token};
    write_private_json(staging / ".owner.json", {{"token", token}});
    Json installed = Json::array();

    for (const auto &component : components) {
        const auto archive = download_tool(component.pin, root, offline, reserve).file;
        progress::report("extract", download_names(component.pin));
        const auto extraction = extract_sdk_archive(archive, component.pin.sha256,
                                                    staging / component.target, reserve);
        verify_component(staging / component.target, component);
        installed.push_back({{"target", component.target},
                             {"revision", component.revision},
                             {"archive_sha256", component.pin.sha256},
                             {"extraction", extraction}});
    }

    const auto files = tree_manifest(staging, true, {}, true);
    write_private_json(staging / "native-deps.json", {{"schema", 1},
                                                      {"host", host},
                                                      {"manifest_sha256", manifest_pin},
                                                      {"components", installed},
                                                      {"files", files.size()},
                                                      {"tree_sha256", sha256_bytes(files.dump())}});

    if (!previous.is_null()) {
        sdk_replace::publish(sdk, staging, previous, move, std::filesystem::remove_all, &lock);
    } else if (!move(staging, sdk)) {
        throw VoyemuError("DEPS_OUTPUT", "cannot publish staged SDK exclusively");
    }

    lock.verify();

    if (read_private_json(sdk / ".owner.json").at("token") == token) {
        std::filesystem::remove(sdk / ".owner.json");
    }

    return result(false, files);
}
} // namespace voyemu

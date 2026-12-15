#include "java_toolchain.hpp"
#include "check.hpp"
#include "disk_space.hpp"
#include "e2fs_helper.hpp"
#include "error.hpp"
#include "interruption.hpp"
#include "java_runtime.hpp"
#include "java_toolchain_identity.hpp"
#include "ordinary_path.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "owner_lock.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "project_files.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include "zip_archive.hpp"
#include <chrono>
#include <fstream>
#include <limits>
#include <set>
#include <thread>
namespace voyemu {
namespace {
constexpr Check need{"JAVA_TOOLCHAIN"};

void ordinary(const std::filesystem::path &p) {
    ordinary_path(p, need, PathForm::Normalized, "normalized absolute path required",
                  "linked input rejected");
}

void relative(const std::string &name) {
    std::filesystem::path p(name);

    need(!name.empty() && name.size() <= 512 && !p.is_absolute() &&
                 name.find('\\') == std::string::npos && name.find(':') == std::string::npos,
         "confined relative path required");

    for (const auto &c : p) {
        need(c != "." && c != ".." && !c.empty(), "relative traversal");
    }
}

std::string hash(const std::filesystem::path &p, std::uint64_t maximum = 256ULL << 20) {
    ordinary(p);
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= maximum,
         "bounded file required");
    const auto epoch = cache_file_identity(p);
    auto result = sha256_file(p);
    need(cache_file_identity(p) == epoch, "file changed during hashing");

    return result;
}

// Shared SDK/library inputs are immutable by exact SHA pin, not exclusive mutable cache files.
Json input_identity(const std::filesystem::path &path) {
    ordinary(path);

    return immutable_input_identity(path);
}

// Waits while another process builds the same helper; the OS releases the lock of a process that
// exits or is killed.
class HelperLock {
public:
    explicit HelperLock(const std::filesystem::path &path) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);

        for (lock_ = owner_lock(path); !lock_->held(); lock_ = owner_lock(path)) {
            interruption::check();
            need(std::chrono::steady_clock::now() < deadline, "helper build lock unavailable");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

private:
    std::unique_ptr<os::FileLock> lock_;
};

std::map<std::string, std::string> library_pins(const std::filesystem::path &root);

void verify_helper_tool_inputs(const std::filesystem::path &root, const Json &inputs) {
    need(Json(library_pins(root)) == inputs.at("dependencies"),
         "helper tool pins changed during preparation");
}

std::map<std::string, std::string> library_pins(const std::filesystem::path &root) {
    std::map<std::string, std::string> result;
    const auto specs = project_file_json(root, "src/prepare/libraries.json", 256 * 1024);

    need(specs.is_array() && specs.size() <= 64, "bounded library specification");

    for (const auto &spec : specs) {
        const auto filename = spec.at("filename").get<std::string>();
        relative(filename);
        need(filename.ends_with(".jar") &&
                     result.emplace("lib/" + filename, spec.at("sha256").get<std::string>()).second,
             "unique library file required");
    }

    const auto tools = project_file_json(root, "src/prepare/toolchain.json", 256 * 1024);

    for (const auto &name : {"d8", "apksigner"}) {
        need(result.emplace(std::string("lib/") + name + ".jar",
                            tools.at("libraries").at(name).at("sha256").get<std::string>())
                     .second,
             "unique SDK library");
    }

    for (const auto &[file, p] : result) {
        (void)file;
        need(sha256_text(p), "library SHA256 required");
    }

    return result;
}

Json verify_helper(const std::filesystem::path &root, const std::filesystem::path &folder) {
    ordinary(folder);
    const auto receipt = read_private_json(folder / "build-receipt.json", 256 * 1024);
    need(receipt.value("schema", 0) == 1 &&
                 receipt.value("kind", std::string{}) == "java-preparation-helper" &&
                 receipt.value("java_release", 0) == 25 &&
                 receipt.at("jar") == "voyemu-java-helper.jar",
         "helper build receipt identity differs");
    const auto jar = folder / "voyemu-java-helper.jar";
    const auto jar_pin = receipt.at("sha256").get<std::string>();
    need(sha256_text(jar_pin) && hash(jar, 128ULL << 20) == jar_pin &&
                 receipt.at("bytes") == std::filesystem::file_size(jar),
         "helper JAR differs from receipt");
    const auto expected = library_pins(root);
    std::set<std::string> actual;
    need(receipt.at("dependencies").is_array() &&
                 receipt.at("dependencies").size() == expected.size(),
         "helper library coverage");

    for (const auto &d : receipt.at("dependencies")) {
        const auto file = d.at("file").get<std::string>();
        relative(file);
        need(actual.insert(file).second && expected.contains(file) &&
                     d.at("sha256") == expected.at(file) &&
                     java_toolchain_input_sha256(folder / file) == expected.at(file) &&
                     d.at("bytes") == std::filesystem::file_size(folder / file),
             "helper library differs from pin");
    }

    bool entry = false;

    for (const auto &e : pinned_zip_inventory(jar, jar_pin)) {
        if (!e.directory && e.name == "com/voyemu/prepare/PreparationMain.class") {
            entry = true;
        }
    }

    need(entry, "PreparationMain class missing");

    return receipt;
}

// Puts one JAR of the pinned Android SDK archive product into the Java SDK of the project unless it
// is there; a catalog label with its version names the archive on the console instead.
void install_sdk_jar(const std::filesystem::path &root, const Json &archive,
                     const std::string &product, const std::string &label,
                     const std::string &version, const std::string &entry, bool exact_name,
                     const std::filesystem::path &target, const std::string &sha256, bool offline,
                     std::uint64_t reserve, const DownloadTransport &transport) {
    if (std::filesystem::exists(std::filesystem::symlink_status(target))) {
        need(java_toolchain_input_sha256(target) == sha256, "existing Java SDK JAR differs");

        return;
    }

    const auto archive_sha = archive.at("sha256").get<std::string>();
    const auto file = download_pinned({archive.at("url").get<std::string>(), archive_sha,
                                       3ULL << 30, DownloadEncoding::raw, product, label, version},
                                      root / ".local/toolchains/downloads/native", offline, reserve,
                                      transport)
                              .file;
    std::string selected;
    std::uint64_t bytes = 0;

    for (const auto &e : pinned_zip_inventory(file, archive_sha, ZipNamePolicy::exact)) {
        if (!e.directory && (exact_name ? e.name == entry : e.name.ends_with("/" + entry))) {
            need(selected.empty(), "ambiguous Java SDK JAR entry");
            selected = e.name;
            bytes = e.bytes;
        }
    }

    need(!selected.empty() && bytes <= 128ULL << 20, "Java SDK JAR entry missing");
    ensure_private_directory(target.parent_path());
    const auto part = target.parent_path() /
                      ("." + target.filename().string() + ".part-" + random_token());

    try {
        extract_pinned_zip_tree(file, archive_sha, {{selected, part, bytes}}, reserve,
                                ZipNamePolicy::exact);
        need(sha256_file(part) == sha256, "extracted Java SDK JAR differs from its pin");
        std::filesystem::rename(part, target);
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        throw;
    }
}

// d8.jar and apksigner.jar of the pinned build tools and android.jar of the pinned platform in
// .local/toolchains/java-sdk, extracted from the archives that deps downloads for the native SDK.
void install_java_sdk(const std::filesystem::path &root, bool offline, std::uint64_t reserve,
                      const DownloadTransport &transport) {
    const auto manifest = project_file_json(root, "src/app/toolchain.json", 256 * 1024),
               tools = project_file_json(root, "src/prepare/toolchain.json", 256 * 1024);
    const auto &sdk = manifest.at("sdk");

    need(sdk.at("compileSdk") == 34 && sdk.at("buildTools") == "36.1.0",
         "registered Java SDK34 required");
    const std::string host = e2fs_helper_host();
    const auto &archives = sdk.at("archives").at(host.substr(0, host.find('-')));
    const auto java_sdk = root / ".local/toolchains/java-sdk";

    for (const auto &name : {"d8", "apksigner"}) {
        install_sdk_jar(root, archives.at("buildTools"), "Android SDK Build-Tools 36.1.0", {}, {},
                        std::string("lib/") + name + ".jar", false,
                        java_sdk / "build-tools/36.1.0/lib" / (std::string(name) + ".jar"),
                        tools.at("libraries").at(name).at("sha256").get<std::string>(), offline,
                        reserve, transport);
    }

    const auto platform = java_sdk / "platforms/android-34/android.jar";
    install_sdk_jar(root, archives.at("platform"), "Android SDK Platform 34", "java_platform", "34",
                    "android-34/android.jar", true, platform,
                    sdk.at("platformJar").at("sha256").get<std::string>(), offline, reserve,
                    transport);
    need(sdk.at("platformJar").at("bytes") == std::filesystem::file_size(platform),
         "platform JAR extent differs");
}

// Extracts the java-helper asset into the fresh folder output and adds the SDK JARs of the
// project, which the asset leaves out.
void extract_java_helper(const std::filesystem::path &root, const std::filesystem::path &asset,
                         const std::string &sha256, const std::filesystem::path &output,
                         std::uint64_t reserve) {
    const auto expected = library_pins(root);
    std::vector<ZipTreeEntry> members;

    for (const auto &e : pinned_zip_inventory(asset, sha256)) {
        need(!e.directory &&
                     (e.name == "voyemu-java-helper.jar" || e.name == "build-receipt.json" ||
                      (expected.contains(e.name) && e.name != "lib/d8.jar" &&
                       e.name != "lib/apksigner.jar")) &&
                     members.size() < expected.size(),
             "unexpected java-helper asset entry");
        members.push_back({e.name, output / e.name, e.bytes});
    }

    ensure_private_directory(output / "lib");
    extract_pinned_zip_tree(asset, sha256, members, reserve);

    for (const auto &name : {"d8", "apksigner"}) {
        const auto file = std::string("lib/") + name + ".jar";
        const auto source = root / ".local/toolchains/java-sdk/build-tools/36.1.0" / file;
        need(java_toolchain_input_sha256(source) == expected.at(file), "Java SDK JAR differs");
        std::filesystem::copy_file(source, output / file);
    }
}
} // namespace

std::string java_toolchain_input_sha256(const std::filesystem::path &p, std::uint64_t maximum,
                                        const std::function<void()> &before_verify) {
    ordinary(p);
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= maximum,
         "bounded file required");
    const auto epoch = input_identity(p);
    auto result = sha256_file(p);

    if (before_verify) {
        before_verify();
    }

    ordinary(p);
    need(input_identity(p) == epoch, "file changed during hashing");

    return result;
}

Json java_helper_source_inputs(const std::filesystem::path &root) {
    // The javaHelper pin of the launcher identifies its helper, in a source checkout as well.
    return {{"schema", 1},
            {"asset_sha256", embedded_toolchain_manifest().at("javaHelper").at("sha256")},
            {"dependencies", library_pins(root)}};
}

void publish_java_helper_directory(const std::filesystem::path &stage,
                                   const std::filesystem::path &destination, const Json &owner,
                                   const std::function<void()> &before_publish) {
    ordinary(stage);
    ordinary(destination);
    need(std::filesystem::is_directory(stage) && !std::filesystem::exists(destination),
         "fresh helper publication required");
    need(owner.at("helper_sha256") == hash(stage / "voyemu-java-helper.jar", 128ULL << 20) &&
                 owner.at("build_receipt_sha256") == hash(stage / "build-receipt.json", 256 * 1024),
         "publication payload differs");
    need(!std::filesystem::exists(stage / "toolchain-receipt.json"),
         "fresh helper ownership receipt required");
    write_private_json(stage / "toolchain-receipt.json", owner);
    need(read_private_json(stage / "toolchain-receipt.json", 512 * 1024) == owner,
         "helper ownership receipt differs");
    need(!std::filesystem::exists(destination), "helper publication destination appeared");

    if (before_publish) {
        before_publish();
    }

    need(os::rename_exclusive(stage, destination), "exclusive helper publication failed");
}

namespace {
Json helper_owner(const std::filesystem::path &folder, const Json &inputs) {
    return {{"schema", 1},
            {"kind", "java-preparation-toolchain"},
            {"fingerprint", sha256_bytes(inputs.dump())},
            {"helper_sha256", hash(folder / "voyemu-java-helper.jar", 128ULL << 20)},
            {"build_receipt_sha256", hash(folder / "build-receipt.json", 256 * 1024)}};
}

// Cache selection supplies the expected key; the receipt cannot select its own identity.
void verify_published_helper(const std::filesystem::path &root, const std::filesystem::path &folder,
                             const Json &inputs) {
    ordinary(folder);
    const auto fingerprint = sha256_bytes(inputs.dump());

    need(std::filesystem::exists(folder / "toolchain-receipt.json"),
         "incomplete helper ownership; retained without adoption");

    const auto owner = read_private_json(folder / "toolchain-receipt.json", 512 * 1024);
    need(owner.value("schema", 0) == 1 &&
                 owner.value("kind", std::string{}) == "java-preparation-toolchain" &&
                 owner.at("fingerprint") == fingerprint,
         "immutable helper ownership/cache key mismatch");
    const auto built = verify_helper(root, folder);
    need(owner.at("helper_sha256") == built.at("sha256") &&
                 owner.at("build_receipt_sha256") ==
                         hash(folder / "build-receipt.json", 256 * 1024),
         "immutable helper receipt mismatch");
}
} // namespace

std::filesystem::path install_java_helper(const std::filesystem::path &root, const Json &pin,
                                          bool offline, std::uint64_t reserve,
                                          const DownloadTransport &transport) {
    ordinary(root);
    const auto inputs = java_helper_source_inputs(root);
    const auto fingerprint = sha256_bytes(inputs.dump());
    const auto cache = root / ".local/toolchains/java-helper", folder = cache / fingerprint;

    if (std::filesystem::exists(folder)) {
        verify_published_helper(root, folder, inputs);
        record_local_asset_use(root, inputs.at("asset_sha256").get_ref<const std::string &>());

        return folder;
    }

    ensure_private_directory(cache);
    HelperLock build_guard(cache / (fingerprint + ".lock"));

    if (std::filesystem::exists(folder)) {
        verify_published_helper(root, folder, inputs);
        record_local_asset_use(root, inputs.at("asset_sha256").get_ref<const std::string &>());

        return folder;
    }

    const auto sha = pin.at("sha256").get<std::string>();
    // A missing or unreachable asset keeps the error of the asset installer.
    const auto asset = install_pinned_asset(root,
                                            {pin.at("url").get<std::string>(),
                                             sha,
                                             128ULL << 20,
                                             DownloadEncoding::raw,
                                             {},
                                             "java_helper"},
                                            offline, reserve, transport);
    const auto stage = root / ".local/build/tmp" / ("java-toolchain-" + random_token());
    ensure_private_directory(stage);
    const auto token = random_token();
    write_private_json(stage / ".owner.json", {{"token", token}});
    const auto output = stage / "helper";

    try {
        extract_java_helper(root, asset, sha, output, reserve);
        verify_helper(root, output);
        verify_helper_tool_inputs(root, inputs);
        publish_java_helper_directory(output, folder, helper_owner(output, inputs));
    } catch (const std::exception &error) {
        write_private_json(stage / "failure.json", {{"schema", 1},
                                                    {"kind", "java-toolchain-failure"},
                                                    {"fingerprint", fingerprint},
                                                    {"logs_retained", true}});
        throw std::runtime_error(std::string(error.what()) + "; diagnostics: " + stage.string());
    }

    if (read_private_json(stage / ".owner.json").at("token") == token) {
        std::filesystem::remove_all(stage);
    }

    return folder;
}

void require_java_helper_target(const Json &helper_pin, bool target) {
    if (target && helper_pin.value("profileTargetSchema", Json{}) != 1) {
        throw VoyemuError("JAVA_HELPER_ASSET_MISSING",
                          "the pinned helper does not support profile build targets");
    }
}

bool java_helper_checks_signing(const Json &helper_pin) {
    return helper_pin.value("signingIdentitySchema", Json{}) == 1;
}

void require_java_helper_signing(const Json &helper_pin) {
    // The launcher no longer checks the platform signing pair itself: a helper that ignores
    // signing.base_certificate_sha256 would sign with a key that the base does not trust.
    if (!java_helper_checks_signing(helper_pin)) {
        throw VoyemuError("JAVA_HELPER_ASSET_MISSING",
                          "the pinned helper does not check the platform signing identity "
                          "against the base");
    }
}

JavaPreparationToolchain ensure_java_preparation_tools(const std::filesystem::path &root,
                                                       bool offline, std::uint64_t reserve) {
    ordinary(root);
    need(std::filesystem::is_directory(root), "project root required");
    const auto java = install_java_runtime(root, embedded_toolchain_manifest().at("javaRuntime"),
                                           offline, reserve);
    const auto home = java.parent_path().parent_path();
    const auto java_sha256 = java_toolchain_input_sha256(java);
    const auto inputs = java_helper_source_inputs(root);
    const auto fingerprint = sha256_bytes(inputs.dump());
    const bool reused =
            std::filesystem::exists(root / ".local/toolchains/java-helper" / fingerprint);

    if (!reused) {
        require_disk_space("JAVA_TOOLCHAIN", root, 512ULL << 20, reserve);
    }

    install_java_sdk(root, offline, reserve, {});
    const auto folder = install_java_helper(root, embedded_toolchain_manifest().at("javaHelper"),
                                            offline, reserve, {});
    need(folder.filename() == fingerprint, "helper pins changed during preparation");
    need(java_toolchain_input_sha256(java) == java_sha256, "Java changed during preparation");
    const auto built = verify_helper(root, folder);
    JavaPreparationToolchain result;
    result.runtime.jdk = home;
    result.runtime.java_sha256 = java_sha256;
    result.runtime.helper = folder / "voyemu-java-helper.jar";
    result.runtime.helper_sha256 = built.at("sha256").get<std::string>();
    result.runtime.receipt = folder / "build-receipt.json";
    result.runtime.receipt_sha256 = hash(result.runtime.receipt, 256 * 1024);
    result.runtime.helper_cache_key = fingerprint;
    result.sdk = root / ".local/toolchains/native-sdk";
    result.platform = root / ".local/toolchains/java-sdk/platforms/android-34/android.jar";
    result.platform_sha256 = java_toolchain_input_sha256(result.platform);
    result.reused = reused;
    result.receipt = {{"schema", 1},
                      {"kind", "java-preparation-tools"},
                      {"fingerprint", fingerprint},
                      {"helper", result.runtime.helper.string()},
                      {"helper_sha256", result.runtime.helper_sha256},
                      {"helper_receipt_sha256", result.runtime.receipt_sha256},
                      {"runtime", "java-runtime"},
                      {"jdk", home.string()},
                      {"java_sha256", java_sha256},
                      {"sdk", result.sdk.string()},
                      {"platform", result.platform.string()},
                      {"platform_sha256", result.platform_sha256},
                      {"reused", reused},
                      {"jdk_downloaded", false},
                      {"shell_required", false},
                      {"node_required", false},
                      {"python_required", false},
                      {"native_sdk_modified", false},
                      {"native_sdk_installed", std::filesystem::is_directory(result.sdk)}};

    return result;
}
} // namespace voyemu

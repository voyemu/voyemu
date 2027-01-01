#include "qnx_host_prebuilt.hpp"
#include "archive_fixture.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "qnx_host.hpp"
#include "qnx_host_windows_cache.hpp"
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <regex>
using namespace voyemu;
namespace {
void check(bool value, const std::string &label) {
    if (!value) {
        throw std::runtime_error("check failed: " + label);
    }
}

std::string failure(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
}

std::string text(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void retained_asset(const std::filesystem::path &root, const std::filesystem::path &asset,
                    const Json &pin) {
    const auto downloads = pinned_asset_cache(root);

    ensure_private_directory(downloads);
    std::filesystem::copy_file(asset, tool_file(root, pin.at("sha256").get<std::string>()));
}

Json asset_pin(const std::filesystem::path &asset) {
    return {{"url", "https://example.invalid/qnx-host.zip"}, {"sha256", sha256_file(asset)}};
}

void source_info_tests(const std::filesystem::path &scratch) {
    const auto payload = scratch / "payload";

    ensure_private_directory(payload);
    write_private_json(payload / "engine", {{"engine", true}});
    const auto identity = cache_file_identity(payload / "engine");

    for (const std::string host : {"macos-arm64", "linux-x64", "windows-x64"}) {
        const auto asset = scratch / (host + ".zip");
        write_qnx_host_asset(payload, asset, false, host);
        const auto pin = asset_pin(asset);
        const auto digest = pin.at("sha256").get<std::string>();
        const auto info = read_pinned_zip_entry(asset, digest, "SOURCE-INFO.txt", 4096);
        check(info.find("Corresponding sources: qnx-host-" + host + "-sources.tar\n") !=
                              std::string::npos &&
                      info.find("Checksum: qnx-host-" + host + "-sources.tar.sha256\n") !=
                              std::string::npos &&
                      info.find("same release.") != std::string::npos &&
                      info.find("Build instructions,") != std::string::npos,
              host + " ZIP names the source companion and its build instructions");
        retained_asset(scratch, asset, pin);
        const auto destination = scratch / host;
        extract_prebuilt_qnx_host(scratch, pin, destination, true, 0, host);
        check(text(destination / "engine") == text(payload / "engine") &&
                      !std::filesystem::exists(destination / "SOURCE-INFO.txt") &&
                      !std::filesystem::exists(payload / "SOURCE-INFO.txt") &&
                      cache_file_identity(payload / "engine") == identity,
              host + " source information remains ZIP metadata and leaves payload unchanged");
    }

    auto bad = qnx_host_source_info("macos-arm64");
    bad[0] = '!';

    for (const auto &[name, info] :
         std::map<std::string, std::string>{{"missing", {}},
                                            {"bad", bad},
                                            {"wrong-host", qnx_host_source_info("linux-x64")}}) {
        const auto asset = scratch / (name + ".zip");
        std::vector<ArchiveFixtureEntry> entries{{"engine", text(payload / "engine")}};

        if (!info.empty()) {
            entries.push_back({"SOURCE-INFO.txt", info});
        }

        write_archive_fixture(asset, entries, true);
        const auto pin = asset_pin(asset);
        retained_asset(scratch, asset, pin);
        const auto destination = scratch / name;
        check(!failure([&] {
                   extract_prebuilt_qnx_host(scratch, pin, destination, true, 0, "macos-arm64");
               }).empty() &&
                      !std::filesystem::exists(destination),
              name + " source information rejected before destination creation");
    }

    check(!failure([&] {
               write_qnx_host_asset(payload, scratch / "unknown.zip", false, "unknown");
           }).empty() &&
                  !std::filesystem::exists(scratch / "unknown.zip"),
          "unknown companion host rejected");
    write_private_json(payload / "SOURCE-INFO.txt", {{"unexpected", true}});
    check(!failure([&] {
               write_qnx_host_asset(payload, scratch / "reserved.zip", false, "macos-arm64");
           }).empty() &&
                  !std::filesystem::exists(scratch / "reserved.zip"),
          "input cannot replace generated source information");
}

void installed_pin_tests(const std::filesystem::path &scratch) {
    // Both production POSIX paths use this installer. Each fixture is an actual pinned ZIP with
    // a valid recipe receipt; the second archive changes the engine without changing the recipe.
    for (const auto &[host, section] :
         std::map<std::string, std::string>{{"macos", "macos_arm64"}, {"linux", "linux_x64"}}) {
        const auto asset_host = host == "macos" ? "macos-arm64" : "linux-x64";
        const auto root = scratch / host;
        ensure_private_directory(root);
        const auto &component = qnx_host_catalog().at(section);
        const auto component_pin = sha256_bytes(component.dump());
        const auto payload = root / "payload";
        ensure_private_directory(payload);
        const auto engine = payload / "qemu-system-aarch64";
        const auto write_payload = [&](const std::string &bytes) {
            {
                std::ofstream out(engine, std::ios::binary);
                out << bytes;
            }
            write_private_json(payload / "qnx-host.json",
                               {{"schema", 1},
                                {"recipe", component},
                                {"component_sha256", component_pin},
                                {"executable_sha256", sha256_file(engine)}});
        };
        ensure_private_directory(payload / "licenses");
        std::ofstream(payload / "COPYING", std::ios::binary) << "GPL fixture";
        std::ofstream(payload / "licenses/duplicate", std::ios::binary) << "GPL fixture";
        write_payload("first engine\n");
        write_qnx_host_asset(payload, root / "first.zip", true, asset_host);
        const auto first_pin = asset_pin(root / "first.zip");
        retained_asset(root, root / "first.zip", first_pin);
        const auto first = install_prebuilt_qnx_host(root, component, first_pin, host, true, 0);
        check(first.at("cached") == false &&
                      text(first.at("executable").get<std::string>()) == "first engine\n",
              host + " first actual asset installed");
        check(install_prebuilt_qnx_host(root, component, first_pin, host, true, 0).at("cached") ==
                      true,
              host + " current asset cache reused");
        write_payload("second engine\n");
        write_qnx_host_asset(payload, root / "second.zip", true, asset_host);
        const auto second_pin = asset_pin(root / "second.zip");
        check(first_pin != second_pin && failure([&] {
                                             install_prebuilt_qnx_host(root, component, second_pin,
                                                                       host, true, 0);
                                         }).starts_with("DOWNLOAD_OFFLINE:"),
              host + " old valid install cannot satisfy a new missing asset");
        retained_asset(root, root / "second.zip", second_pin);
        const auto second = install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
        const std::filesystem::path installed = second.at("directory").get<std::string>();
        const auto receipt = read_private_json(installed / "qnx-host.json");
        check(second.at("cached") == false && first.at("directory") != second.at("directory") &&
                      text(second.at("executable").get<std::string>()) == "second engine\n" &&
                      text(first.at("executable").get<std::string>()) == "first engine\n" &&
                      receipt.at("archive_sha256") == second_pin.at("sha256"),
              host + " changed pin installs actual new bytes without removing old install");
        check(install_prebuilt_qnx_host(root, component, second_pin, host, true, 0).at("cached") ==
                      true,
              host + " new asset cache reused");
        // The engine records the recipe it was built from; a recipe whose pins moved to another
        // download location keeps it, a recipe with other pinned bytes does not.
        auto relocated_recipe = component;
        relocated_recipe["source"]["url"] = "https://example.invalid/moved/qemu.tar.xz";
        const auto relocated = install_prebuilt_qnx_host(root, relocated_recipe, second_pin, host,
                                                         true, 0);
        check(relocated.at("cached") == true && relocated.at("directory") == second.at("directory"),
              host + " engine kept when its recipe pins move to another URL");
        auto changed = component;
        changed["source"]["sha256"] = std::string(64, 'f');
        check(failure([&] {
                  install_prebuilt_qnx_host(root, changed, second_pin, host, true, 0);
              }).starts_with("QNX_HOST:"),
              host + " engine of other recipe bytes rejected");
        const auto executable = std::filesystem::path(second.at("executable").get<std::string>());

        if (!os::host_windows) {
            std::filesystem::permissions(executable, std::filesystem::perms::all);
            const auto unsafe = cache_file_identity(executable);
            check(!failure([&] {
                       install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
                   }).empty() &&
                          cache_file_identity(executable) == unsafe,
                  "unsafe engine rejected without repair");
            using P = std::filesystem::perms;
            std::filesystem::permissions(executable, P::owner_all | P::group_read | P::group_exec);
        }

        const auto license = tool_file(root, sha256_bytes("GPL fixture"), ToolFile::license);
        check(text(license) == "GPL fixture" && !std::filesystem::exists(installed / "licenses"),
              "shared license");

        if (!os::host_windows) {
            const auto plan = qnx_host_files(root, component, host,
                                             second_pin.at("sha256").get<std::string>());

            for (const auto &path :
                 {license, installed / "files.json", installed / "qnx-host.json", plan.archive}) {
                const auto mode = std::filesystem::status(path).permissions();
                std::filesystem::permissions(path, std::filesystem::perms::all);
                const auto before = cache_file_identity(path);
                check(!failure([&] {
                           verify_qnx_installation(root, plan);
                       }).empty() &&
                              cache_file_identity(path) == before,
                      "verification reused unsafe input");

                if (path == plan.archive || path == license) {
                    check(!failure([&] {
                               verify_qnx_members(root, plan);
                           }).empty(),
                          "member verification reused unsafe input");
                }

                std::filesystem::permissions(path, mode);
            }

            check(!failure([&] {
                       verify_qnx_installation(root, plan);
                   }).empty(),
                  "verification reused a changed archive");
        }

        export_qnx_host_tree(root, component, host, second_pin.at("sha256").get<std::string>(),
                             root / "out");
        check(text(root / "out/licenses/duplicate") == text(license) &&
                      text(root / "out/COPYING") == text(license) &&
                      text(root / "out/qnx-host.json") == text(payload / "qnx-host.json") &&
                      text(root / "out/SOURCE-INFO.txt") == qnx_host_source_info(asset_host),
              "engine export");
        std::ofstream(license) << "bad";
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              "changed license");
        std::ofstream(license) << "GPL fixture";
        auto collision = receipt;
        auto digest = second_pin.at("sha256").get<std::string>();
        digest.back() = digest.back() == '0' ? '1' : '0';
        collision["archive_sha256"] = digest;
        write_private_json(installed / "qnx-host.json", collision);
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              host + " complete archive SHA checked beyond directory prefix");
        auto malformed = receipt;
        malformed.erase("archive_sha256");
        write_private_json(installed / "qnx-host.json", malformed);
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              host + " incomplete installed archive receipt rejected");
        write_private_json(installed / "qnx-host.json", receipt);
        {
            std::ofstream out(executable, std::ios::app);
            out << "tampered";
        }
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              host + " changed installed executable rejected");
        {
            std::ofstream out(executable);
            out << "second engine\n";
        }
        std::filesystem::create_hard_link(executable, root / "alias");
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              host + " aliased installed executable rejected");
        std::filesystem::remove(root / "alias");
        const auto moved = root / "moved";
        std::filesystem::rename(installed, moved);
        std::filesystem::create_directory_symlink(moved, installed);
        check(!failure([&] {
                   install_prebuilt_qnx_host(root, component, second_pin, host, true, 0);
               }).empty(),
              host + " linked installed directory rejected");
        std::filesystem::remove(installed);
        std::filesystem::rename(moved, installed);
    }

    // Windows pins the runtime closure in its recipe. Two valid ZIP representations of the same
    // closure must still install under the selected archive pin.
    const auto root = scratch / "windows";
    const auto payload = root / "payload";
    ensure_private_directory(payload);
    Json files = Json::object();

    for (const auto &name : {"qemu-system-aarch64.exe", "zlib1.dll"}) {
        write_private_json(payload / name, {{"fixture", name}});
        files[name] = {{"sha256", sha256_file(payload / name)},
                       {"bytes", std::filesystem::file_size(payload / name)}};
    }

    const Json component{
            {"version", "11.1.2"},
            {"verified_runtime",
             {{"files", files},
              {"qnx_file_backend",
               {{"schema", 1},
                {"version", "11.1.2"},
                {"engine_sha256", files.at("qemu-system-aarch64.exe").at("sha256")}}}}}};
    write_qnx_host_asset(payload, root / "first.zip", false, "windows-x64");
    const auto first_pin = asset_pin(root / "first.zip");
    retained_asset(root, root / "first.zip", first_pin);
    const auto first = install_cached_windows_qnx_host(root, component, 0, first_pin, true);
    auto archive = text(root / "first.zip");
    archive[10] = 1; // Valid local-header DOS time; runtime contents and recipe stay unchanged.
    {
        std::ofstream out(root / "second.zip", std::ios::binary);
        out << archive;
    }
    const auto second_pin = asset_pin(root / "second.zip");
    check(first_pin != second_pin && failure([&] {
                                         install_cached_windows_qnx_host(root, component, 0,
                                                                         second_pin, true);
                                     }).starts_with("DOWNLOAD_OFFLINE:"),
          "old valid Windows install cannot bypass the new archive");
    retained_asset(root, root / "second.zip", second_pin);
    const auto second = install_cached_windows_qnx_host(root, component, 0, second_pin, true);
    const std::filesystem::path installed = second.at("directory").get<std::string>();
    const auto receipt = read_private_json(installed / "qnx-host.json");
    check(first.at("directory") != second.at("directory") && second.at("cached") == false &&
                  receipt.at("archive_sha256") == second_pin.at("sha256") &&
                  first.at("executable") == second.at("executable") &&
                  sha256_file(second.at("executable").get<std::string>()) ==
                          files.at("qemu-system-aarch64.exe").at("sha256").get<std::string>() &&
                  install_cached_windows_qnx_host(root, component, 0, second_pin, true)
                                  .at("cached") == true,
          "Windows installs and reuses the actual selected archive with the pinned closure");
    const auto file = qnx_host_bindings_path(root), worker = root / "worker.exe";
    const auto angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
    ensure_private_directory(angle);
    Json angle_pins = Json::object();

    for (const auto &name : {"libEGL.dll", "libGLESv2.dll"}) {
        write_private_json(angle / name, {{"name", name}});
        angle_pins[std::string("emulator/lib64/gles_angle/") + name] = sha256_file(angle / name);
    }

    write_private_json(worker, {{"worker", 1}});
    const WindowsFactory factory{root, worker, component, second_pin, angle_pins};
    const auto original = factory.prepare(QnxEngineMode::Offline, 0);
    auto mixed = read_private_json(file);
    mixed["posix-test"] = "keep";
    write_private_json(file, mixed);
    const auto before = read_qnx_host_binding_file(file);
    check(factory.prepare(QnxEngineMode::Installed, 0) == original &&
                  cache_file_identity(file) == before.identity,
          "warm Windows factory");
    const auto refuse = [&](const Json &unknown) {
        write_private_json(file, unknown);
        const auto old = read_qnx_host_binding_file(file);
        check(!failure([&] {
                   factory.view(unknown);
               }).empty() &&
                      !failure([&] {
                           factory.prepare(QnxEngineMode::Installed, 0);
                       }).empty() &&
                      cache_file_identity(file) == old.identity && text(file) == old.bytes,
              "foreign Windows section preserved");
    };
    refuse(Json{{"schema", 1}});
    auto unknown = mixed;
    unknown["windows"]["pins"][1]["sha256"] = sha256_bytes("external");
    refuse(unknown);
    unknown = mixed;
    unknown["windows"]["qnx_file_backend"]["engine_sha256"] = sha256_bytes("foreign");
    refuse(unknown);
    write_private_json(file, mixed);
    write_private_json(worker, {{"worker", 2}});
    const auto backup = file.parent_path() / ("portable-host-" + before.pin + ".previous.json");

    if (!os::host_windows) {
        const auto proof = file.parent_path() /
                           ("windows-factory-" + sha256_bytes(original.dump()) + ".json");
        const auto archive = tool_file(root, second_pin.at("sha256").get<std::string>());
        const std::filesystem::path lock = file.string() + ".factory.lock";
        const std::filesystem::path exe = second.at("executable").get<std::string>();

        for (const auto &path : {proof, file, worker, archive, exe, angle / "libEGL.dll", lock,
                                 installed / "files.json", installed / "qnx-host.json"}) {
            const auto mode = std::filesystem::status(path).permissions();
            std::filesystem::permissions(path, std::filesystem::perms::all);
            const auto epoch = cache_file_identity(path);
            check(!failure([&] {
                       factory.prepare(QnxEngineMode::Installed, 0);
                   }).empty() &&
                          text(file) == before.bytes && !std::filesystem::exists(backup) &&
                          cache_file_identity(path) == epoch,
                  "unsafe Windows input published a binding or backup");
            std::filesystem::permissions(path, mode);
        }
    }

    write_private_json(backup, {{"foreign", true}});
    check(!failure([&] {
               factory.prepare(QnxEngineMode::Installed, 0);
           }).empty() &&
                  text(file) == before.bytes,
          "foreign previous retained");
    std::filesystem::remove(backup);
    unsigned validations = 0;
    check(!failure([&] {
               factory.prepare_checked(QnxEngineMode::Installed, 0, [&] {
                   if (++validations == 2) {
                       check(text(file) != before.bytes,
                             "failure injected after a real replacement");
                       throw std::runtime_error("post-publication fault");
                   }
               });
           }).empty() &&
                  validations == 2 && text(file) == before.bytes && text(backup) == before.bytes,
          "Windows failure restored exact bytes");
    validations = 0;
    const Json foreign{{"foreign", true}};
    check(failure([&] {
              factory.prepare_checked(QnxEngineMode::Installed, 0, [&] {
                  if (++validations == 2) {
                      write_private_json(file, foreign);
                      throw std::runtime_error("concurrent publication");
                  }
              });
          }).starts_with("HOST_REFRESH_ROLLBACK:") &&
                  read_private_json(file) == foreign && text(backup) == before.bytes,
          "Windows rollback must not overwrite a foreign replacement");
    write_private_json_bytes(file, before.bytes);
    const auto refreshed = factory.prepare(QnxEngineMode::Installed, 0);
    check(refreshed != original && factory.view(read_private_json(file)) == refreshed &&
                  read_private_json(file).at("posix-test") == "keep" &&
                  text(backup) == before.bytes,
          "Windows factory refresh and preserved POSIX section");
    write_private_json(worker, {{"worker", 1}});
    check(factory.prepare(QnxEngineMode::Installed, 0) == original && text(file) == before.bytes,
          "Windows reverse refresh");
    write_private_json(angle / "libEGL.dll", {{"foreign", true}});
    check(!failure([&] {
               factory.prepare(QnxEngineMode::Installed, 0);
           }).empty() &&
                  text(file) == before.bytes,
          "unverified ANGLE rejected");
    auto collision = receipt;
    auto digest = second_pin.at("sha256").get<std::string>();
    digest.back() = digest.back() == '0' ? '1' : '0';
    collision["archive_sha256"] = digest;
    write_private_json(installed / "qnx-host.json", collision);
    check(!failure([&] {
               install_cached_windows_qnx_host(root, component, 0, second_pin, true);
           }).empty(),
          "Windows full archive SHA checked beyond directory prefix");
    write_private_json(installed / "qnx-host.json", receipt);
    auto malformed = receipt;
    malformed["archive_sha256"] = 1;
    write_private_json(installed / "qnx-host.json", malformed);
    check(!failure([&] {
               install_cached_windows_qnx_host(root, component, 0, second_pin, true);
           }).empty(),
          "Windows malformed installed archive receipt rejected");
    write_private_json(installed / "qnx-host.json", receipt);
    write_private_json(
            std::filesystem::path(second.at("executable").get<std::string>()).parent_path() /
                    "foreign.dll",
            {{"foreign", true}});
    check(!failure([&] {
               install_cached_windows_qnx_host(root, component, 0, second_pin, true);
           }).empty(),
          "foreign Windows installed payload remains rejected");
    // The executable can exceed MAX_PATH even when its parent does not.
    const auto engine = path_from_utf8(second.at("executable").get<std::string>());
    check(engine == engine.lexically_normal() &&
                  engine.parent_path().parent_path() == pinned_asset_cache(root),
          "the installed executable keeps its logical path");
    std::filesystem::remove(os::filesystem_call_path(engine));
}
} // namespace

// Usage: qnx_host_prebuilt_test <project root>
int main(int argc, char **argv) {
    try {
        check(argc == 2 && std::filesystem::is_directory(argv[1]), "project root argument");

        // A published engine is pinned by the release URL of its tag, named by the input key of the
        // build that published it, and its asset; a pending one is null.
        for (const auto &[section, host] :
             std::map<std::string, std::string>{{"macos_arm64", "macos-arm64"},
                                                {"linux_x64", "linux-x64"},
                                                {"windows_file_backend", "windows-x64"}}) {
            const auto pin = qnx_host_prebuilt_pin(section);

            if (pin.is_null()) {
                continue;
            }

            const auto sha = pin.at("sha256").get<std::string>();
            check(std::regex_match(sha, std::regex("[0-9a-f]{64}")) &&
                          std::regex_match(
                                  pin.at("url").get<std::string>(),
                                  std::regex("https://github\\.com/voyemu/voyemu-deps/releases/"
                                             "download/qnx-host-" +
                                             host + "-[0-9a-f]{8}/qnx-host-" + host + "\\.zip")),
                  "release asset pin of " + section);
        }

        check(qnx_host_prebuilt_pin(Json(), "macos_arm64").is_null() &&
                      qnx_host_prebuilt_pin(Json::object(), "macos_arm64").is_null(),
              "missing pin is pending");
        const Json published = {{"url", "https://example.invalid/qnx-host.zip"},
                                {"sha256", std::string(64, 'a')}};
        check(qnx_host_asset_missing(nullptr).find("not published yet") != std::string::npos &&
                      qnx_host_asset_missing(published).empty(),
              "a pending pin is unavailable");
        check(qnx_host_asset_missing(nullptr).find("src/dev/qnx/qnx-host-build.cmake") !=
                      std::string::npos,
              "the unavailable engine names its CMake recipe");
        {
            // The engine is installed like every other release asset: HTTP 404 is ASSET_MISSING,
            // the launcher has no source build to fall back to, and other failures stay as they
            // are.
            // Both fixtures live in the runner's private TMPDIR, never in the checkout.
            const auto missing_root =
                    std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                    ("qnx-host-missing-test-" + random_token());
            ensure_private_directory(missing_root);
            const auto unpublished = failure([&] {
                extract_prebuilt_qnx_host(
                        missing_root, published, missing_root / "engine", false, 0, "linux-x64", {},
                        [](const DownloadPin &, const DownloadSink &) {
                            throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
                        });
            });
            const auto unreachable = failure([&] {
                extract_prebuilt_qnx_host(
                        missing_root, published, missing_root / "engine", false, 0, "linux-x64", {},
                        [](const DownloadPin &, const DownloadSink &) {
                            throw os::HttpsFailure(os::HttpsFailure::Kind::unreachable, 0,
                                                   "fixture");
                        });
            });
            std::filesystem::remove_all(missing_root);
            check(unpublished.starts_with("ASSET_MISSING: ") &&
                          unpublished.find("https://example.invalid/qnx-host.zip") !=
                                  std::string::npos,
                  "an unpublished engine asset is missing: " + unpublished);
            check(!unreachable.empty() && !unreachable.starts_with("ASSET_MISSING"),
                  "a network failure stays a download failure: " + unreachable);
        }
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("qnx-host-prebuilt-test-" + random_token());
        ensure_private_directory(scratch);
        const std::map<std::string, std::string> files{
                {"licenses/qemu/COPYING", "GPL text\n"},
                {"qemu-system-aarch64", std::string("engine\0bytes", 12)}};
        const auto installed = scratch / "installed";

        for (const auto &[name, bytes] : files) {
            ensure_private_directory((installed / name).parent_path());
            std::ofstream out(installed / name, std::ios::binary);
            out << bytes;
        }

        write_private_json(installed / "qnx-host.json", Json{{"schema", 1}});
        write_qnx_host_asset(installed, scratch / "with-receipt.zip", true, "macos-arm64");
        write_qnx_host_asset(installed, scratch / "asset.zip", false, "macos-arm64");
        check(failure([&] {
                  write_qnx_host_asset(installed, scratch / "asset.zip", false, "macos-arm64");
              }).starts_with("QNX_HOST:"),
              "existing asset path rejected");
        check(text(scratch / "with-receipt.zip").size() > text(scratch / "asset.zip").size(),
              "receipt packed only on request");
        std::filesystem::rename(installed, scratch / "moved");
        write_qnx_host_asset(scratch / "moved", scratch / "again.zip", false, "macos-arm64");
        const auto asset = text(scratch / "asset.zip");
        check(text(scratch / "again.zip") == asset, "equal engines give equal assets");
        // The tree that the workflow packs holds the same members as the stored archive.
        write_qnx_host_tree(scratch / "moved", scratch / "tree", true, "macos-arm64");
        check(failure([&] {
                  write_qnx_host_tree(scratch / "moved", scratch / "tree", true, "macos-arm64");
              }).starts_with("QNX_HOST:"),
              "existing tree path rejected");
        std::vector<std::string> members;

        for (const auto &entry : std::filesystem::recursive_directory_iterator(scratch / "tree")) {
            if (entry.is_regular_file()) {
                members.push_back(
                        entry.path().lexically_relative(scratch / "tree").generic_string());
            }
        }

        std::sort(members.begin(), members.end());
        check(members == std::vector<std::string>{"SOURCE-INFO.txt", "licenses/qemu/COPYING",
                                                  "qemu-system-aarch64", "qnx-host.json"},
              "the tree holds the engine files, the receipt and SOURCE-INFO.txt");
        check(text(scratch / "tree/SOURCE-INFO.txt") == qnx_host_source_info("macos-arm64") &&
                      text(scratch / "tree/qemu-system-aarch64") == files.at("qemu-system-aarch64"),
              "the tree holds the member bytes");
        const auto sha = sha256_bytes(asset);
        const Json pin{{"url", "https://example.invalid/qnx-host.zip"}, {"sha256", sha}};
        check(qnx_host_prebuilt_pin(Json{{"macos_arm64", pin}}, "macos_arm64") == pin,
              "published pin selected");
        check(failure([&] {
                  extract_prebuilt_qnx_host(scratch, pin, scratch / "missing", true, 0,
                                            "macos-arm64");
              }).starts_with("DOWNLOAD_OFFLINE:"),
              "missing asset is reported offline");
        const auto cache = pinned_asset_cache(scratch);
        ensure_private_directory(cache);
        {
            std::ofstream out(tool_file(scratch, sha), std::ios::binary);
            out << asset;
        }
        const auto engine = scratch / "engine";
        extract_prebuilt_qnx_host(scratch, pin, engine, true, 0, "macos-arm64");

        for (const auto &[name, bytes] : files) {
            check(text(engine / name) == bytes, "extracted " + name);
        }

        check(!std::filesystem::exists(engine / "qnx-host.json"), "receipt left out");

        check(failure([&] {
                  extract_prebuilt_qnx_host(scratch, pin, engine, true, 0, "macos-arm64");
              }).starts_with("QNX_HOST:"),
              "existing destination rejected");
        {
            std::ofstream out(tool_file(scratch, sha), std::ios::binary);
            out << asset << "changed";
        }
        check(failure([&] {
                  extract_prebuilt_qnx_host(scratch, pin, scratch / "changed", true, 0,
                                            "macos-arm64");
              }).starts_with("DOWNLOAD_"),
              "changed asset rejected");
        check(!std::filesystem::exists(scratch / "changed"), "rejected asset extracts nothing");
        source_info_tests(scratch / "source-info");
        installed_pin_tests(scratch / "installed-pin");
        std::filesystem::remove_all(scratch);
        std::cout << "prebuilt QNX engine installation passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

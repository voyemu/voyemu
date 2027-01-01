#include "android_java.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "os/state_file.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <vector>
using namespace voyemu;

namespace {
void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// A release asset that is not published yet: HTTP 404.
void missing(const DownloadPin &, const DownloadSink &) {
    throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
}

// A host without network.
void unreachable(const DownloadPin &, const DownloadSink &) {
    throw os::HttpsFailure(os::HttpsFailure::Kind::unreachable, 0, "fixture");
}
} // namespace

int main(int argc, char **) {
    try {
        check(argc == 1, "usage: no arguments");
        const std::string bytes = "PK guest java";
        const auto sha = sha256_bytes(bytes);
        const Json pin = {{"url",
                           "https://github.com/voyemu/voyemu/releases/download/android-java-0/"
                           "android-java.zip"},
                          {"sha256", sha}};
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("voyemu-android-java-" + random_token());
        ensure_private_directory(scratch);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        } cleanup{scratch};
        int served = 0;
        const DownloadTransport serve = [&](const DownloadPin &requested,
                                            const DownloadSink &sink) {
            check(requested.sha256 == sha, "the pinned asset is requested");
            ++served;
            sink(bytes);
        };

        const auto unpublished = scratch / "unpublished";
        ensure_private_directory(unpublished);
        const auto failure = [&](bool offline, const DownloadTransport &transport) {
            try {
                install_android_java(unpublished, pin, offline, 0, transport);
            } catch (const std::exception &error) {
                return std::string(error.what());
            }

            return std::string();
        };
        check(failure(false, missing).starts_with("ASSET_MISSING:"),
              "an unpublished asset is missing; nothing is compiled instead");
        check(failure(true, missing).starts_with("DOWNLOAD_OFFLINE:"),
              "an asset that is not cached offline stays an offline miss");
        check(!std::filesystem::exists(unpublished / ".local/toolchains/android-java"),
              "a missing asset installs nothing");
        bool network = false;
        try {
            install_android_java(unpublished, pin, false, 0, unreachable);
        } catch (const std::exception &error) {
            network = std::string_view(error.what()).starts_with("DOWNLOAD_HTTP: no connection");
        }

        check(network, "a network failure is an error, not a build from source");
        std::cout << "PASS unpublished\n";

        const auto downloaded = scratch / "downloaded";
        ensure_private_directory(downloaded);
        const auto archive = install_android_java(downloaded, pin, false, 0, serve);
        check(archive == downloaded / ".local/toolchains" / ("android-java-" + sha + ".zip") &&
                      sha256_file(archive) == sha && served == 1,
              "the asset is installed by its pin");
        check(install_android_java(downloaded, pin, true, 0, missing) == archive && served == 1,
              "an installed asset is reused offline");
        std::cout << "PASS download\n";

        auto tampered = pin;
        tampered["sha256"] = std::string(64, 'a');
        const auto foreign = scratch / "foreign";
        ensure_private_directory(foreign);
        bool rejected = false;

        try {
            install_android_java(foreign, tampered, false, 0, [&](const auto &, const auto &sink) {
                sink(bytes);
            });
        } catch (const std::exception &) {
            rejected = true;
        }

        check(rejected &&
                      !std::filesystem::exists(android_asset_path(foreign, std::string(64, 'a'))),
              "a download that differs from the pin is rejected");
        std::cout << "PASS tampered download\n";

        namespace fs = std::filesystem;
        check(!fs::exists(downloaded / ".local/toolchains/downloads") &&
                      !fs::exists(downloaded / ".local/toolchains/android-java") &&
                      fs::hard_link_count(archive) == 1,
              "no duplicate tree");
        const auto reject = [&](const fs::path &root) {
            try {
                install_android_java(root, pin, false, 0, serve);
            } catch (const VoyemuError &) {
                return;
            }

            throw std::runtime_error("invalid installation accepted");
        };
        const auto legacy = scratch / "legacy";
        const auto old = legacy / ".local/toolchains/android-java" / sha / "android-java.zip";
        ensure_private_directory(old.parent_path());
        std::ofstream(old) << bytes;
        const auto blob = legacy / ".local/toolchains/downloads/assets" / (sha + ".blob");
        ensure_private_directory(blob.parent_path());
        std::ofstream(blob) << bytes;
        check(selected_android_asset(legacy, sha).empty(), "old layouts are not installations");
        std::ofstream(android_asset_path(legacy, sha)) << "bad";
        reject(legacy);

        auto insecure = pin;
        insecure["url"] = "http://example.invalid/android-java.zip";
        bool invalid_url = false;
        try {
            install_android_java(downloaded, insecure, true, 0, missing);
        } catch (const VoyemuError &error) {
            invalid_url = error.code() == "DOWNLOAD_PIN";
        }

        check(invalid_url, "warm cache cannot bypass URL validation");

        const auto *env = std::getenv("VOYEMU_WORK_DIR");
        const std::string saved = env ? env : "";
        const auto workspace = [&](const fs::path &path) {
            check(os::set_environment_variable("VOYEMU_WORK_DIR", path.string()), "set W");
        };
        const auto tools = unpublished / ".local/toolchains";
        const auto fresh = scratch / "fresh";
        workspace(scratch / "absent");
        reject(fresh);
        check(!fs::exists(fresh) && !fs::exists(scratch / "absent"), "validate W before writes");
        workspace(tools);
        reject(unpublished);
        workspace(tools / "missing");
        reject(unpublished);
        check(fs::is_empty(tools), "no staging under toolchains");
        const auto work = scratch / "work";
        ensure_private_directory(work);
        workspace(work);

        if (!os::host_windows) {
            fs::create_directory_symlink(tools, work / "tmp");
            reject(unpublished);
            fs::remove(work / "tmp");
            fs::permissions(work, fs::perms::others_write, fs::perm_options::add);
            reject(unpublished);
            check(!fs::exists(work / "tmp"), "untrusted workspace unchanged");
            fs::permissions(work, fs::perms::owner_all);
        }

        fs::create_directory(work / "tmp");
        const auto mode = fs::status(work / "tmp").permissions();

        if (!os::host_windows) {
            fs::permissions(work / "tmp", fs::perms::group_write, fs::perm_options::add);
            reject(unpublished);
            check(fs::is_empty(work / "tmp") &&
                          fs::status(work / "tmp").permissions() == (mode | fs::perms::group_write),
                  "do not repair an unsafe parent");
            fs::permissions(work / "tmp", mode);
        }

        const auto other = work / "tmp/.part-unrelated";
        std::ofstream(other) << "keep";
        check(failure(false, missing).starts_with("ASSET_MISSING:") &&
                      fs::status(work / "tmp").permissions() == mode &&
                      sha256_file(other) == sha256_bytes("keep") &&
                      std::distance(fs::directory_iterator(work / "tmp"),
                                    fs::directory_iterator{}) == 1,
              "failed staging removes only its own files and preserves parent mode");
        check(os::set_environment_variable("VOYEMU_WORK_DIR", saved), "restore W");

        // A warm cache must not issue or stage through a workspace inside the asset store: the
        // store itself, a subdirectory of it and a case alias of its name all refuse offline and
        // online, while the store keeps its file, permissions, neighbors and transfer count.
        std::vector<std::string> listing;
        const auto names = [&](const fs::path &directory) {
            std::vector<std::string> found;

            for (const auto &entry : fs::directory_iterator(directory)) {
                found.push_back(entry.path().filename().string());
            }

            std::sort(found.begin(), found.end());

            return found;
        };
        const auto refused_download_cache = [&](const fs::path &root, bool offline) {
            try {
                (void)install_android_java(root, pin, offline, 0, missing);
            } catch (const VoyemuError &error) {
                return error.code() == "DOWNLOAD_CACHE" || error.code() == "DOWNLOAD_PATH";
            }

            return false;
        };
        const auto warm = scratch / "warm-store";
        ensure_private_directory(warm);
        const auto warm_archive = android_asset_path(warm, sha);
        ensure_private_directory(warm_archive.parent_path());
        std::ofstream(warm_archive) << bytes;
        fs::permissions(warm_archive, fs::perms::owner_read | fs::perms::owner_write);
        const auto original_mode = fs::status(warm_archive).permissions();
        check(os::host_windows || original_mode == (fs::perms::owner_read | fs::perms::owner_write),
              "POSIX warm cache starts private");
        const auto warm_name = warm_archive.filename().string();
        ensure_private_directory(warm_archive.parent_path() / "sub");

        for (const auto inside :
             {fs::path(warm_archive.parent_path()), warm_archive.parent_path() / "sub"}) {
            workspace(inside);
            bool issued = false;

            try {
                (void)selected_android_asset(warm, sha);
            } catch (const VoyemuError &) {
                issued = true;
            }

            check(issued, "an unsafe workspace refuses a warm cache read");
            check(refused_download_cache(warm, true) && refused_download_cache(warm, false) &&
                          fs::status(warm_archive).permissions() == original_mode &&
                          sha256_file(warm_archive) == sha && served == 1 &&
                          fs::is_empty(warm_archive.parent_path() / "sub"),
                  "a warm cache refuses a workspace inside the store");
        }

        listing = names(warm_archive.parent_path());
        check(listing == std::vector<std::string>{warm_name, "sub"},
              "the store keeps its neighbors");

        const auto alias = warm / ".local/TOOLCHAINS";

        if (!os::host_windows && fs::exists(alias)) {
            workspace(alias);
            check(refused_download_cache(warm, true) && refused_download_cache(warm, false) &&
                          served == 1 && names(warm_archive.parent_path()) == listing,
                  "a case alias of the store name refuses staging");
        }

        // An unsafe tmp refuses before any new directory appears: a fresh root keeps no new
        // .local, the tmp entry itself stays untouched, and nothing is served.
        const auto strict = scratch / "strict";
        const auto strict_work = strict / "w";
        ensure_private_directory(strict_work);
        workspace(strict_work);
        fs::create_directory(strict_work / "tmp");
        listing = names(strict_work);

        if (!os::host_windows) {
            const auto open = fs::perms::owner_all | fs::perms::group_write |
                              fs::perms::others_write;
            fs::permissions(strict_work / "tmp", open, fs::perm_options::replace);
            check(refused_download_cache(strict, true) && refused_download_cache(strict, false) &&
                          !fs::exists(strict / ".local") &&
                          fs::status(strict_work / "tmp").permissions() == open &&
                          names(strict_work) == listing && served == 1,
                  "an unsafe tmp refuses before a new directory appears");
        }

        fs::remove(strict_work / "tmp");
        std::ofstream(strict_work / "tmp") << "not a directory";
        check(!os::trusted_directory(strict_work / "tmp") && refused_download_cache(strict, true) &&
                      refused_download_cache(strict, false) && !fs::exists(strict / ".local") &&
                      names(strict_work) == listing &&
                      sha256_file(strict_work / "tmp") == sha256_bytes("not a directory") &&
                      served == 1,
              "a stale tmp file refuses without writes");
        fs::remove(strict_work / "tmp");
        fs::create_directory(strict_work / "tmp");
        check(install_android_java(warm, pin, true, 0, missing) == warm_archive &&
                      names(strict_work / "tmp").empty(),
              "a warm cache reuses an ordinary tmp without new files");

        // A fixture root below the workspace tmp is valid staging: the store may live below tmp,
        // while the exclusively created staging leaf never contains it.
        const auto nested = scratch / "nested";
        ensure_private_directory(nested);
        workspace(nested);
        const auto nested_root = nested / "tmp" / "fixture-root";
        ensure_private_directory(nested_root);
        check(install_android_java(nested_root, pin, false, 0,
                                   [&](const auto &, const auto &sink) {
                                       sink(bytes);
                                   }) == android_asset_path(nested_root, sha),
              "a fixture root below the workspace tmp is valid staging");
        check(install_android_java(nested_root, pin, true, 0, missing) ==
                      android_asset_path(nested_root, sha),
              "the nested fixture repeats offline");
        check(os::set_environment_variable("VOYEMU_WORK_DIR", saved), "restore W");

        if (!os::host_windows) {
            const auto linked = scratch / "linked";
            ensure_private_directory(linked);
            fs::create_directory_symlink(legacy / ".local", linked / ".local");
            reject(linked);

            for (const auto extra :
                 {fs::perms::owner_exec, fs::perms::group_read, fs::perms::others_write}) {
                fs::permissions(archive, extra, fs::perm_options::add);
                reject(downloaded);
                fs::permissions(archive, extra, fs::perm_options::remove);
            }
        }

        fs::create_hard_link(archive, scratch / "alias");
        reject(downloaded);
        check(served == 1, "bad cache never triggers a download");
        const auto local = scratch / "local";
        ensure_private_directory(local / "profiles");
        ensure_private_directory(local / "src/app");
        ensure_private_directory((local / local_asset_list).parent_path());
        std::ofstream(local / "local.zip") << bytes;
        std::ofstream(local / local_asset_list) << sha << "  local.zip\n";

        for (int i = 0; i != 2; ++i) {
            LocalAssetUse use(local);
            Json receipt = Json::object();
            check(install_android_java(local, pin, true, 0, missing) ==
                          android_asset_path(local, sha),
                  "local offline");
            use.save(receipt);
            check(receipt.at("unpublished_assets") == Json::array({sha}), "retain local asset");
        }

        check(failure(false,
                      [&](const auto &, const auto &sink) {
                          sink("partial");
                          unreachable({}, {});
                      }).starts_with("DOWNLOAD_HTTP:") &&
                      fs::is_empty(unpublished / ".local/toolchains"),
              "partial transfer unpublished");
        bool short_space = false;
        try {
            install_android_java(unpublished, pin, false, 1ULL << 62, serve);
        } catch (const VoyemuError &error) {
            short_space = error.code() == "DOWNLOAD_SPACE";
        }

        check(short_space && served == 1 && fs::is_empty(unpublished / ".local/toolchains"),
              "reserve checked before download");

        for (const auto &bad : {sha.substr(0, 12), std::string(64, 'A'), std::string("../bad")}) {
            bool invalid = false;
            try {
                auto wrong = pin;
                wrong["sha256"] = bad;
                install_android_java(unpublished, wrong, false, 0, serve);
            } catch (const VoyemuError &error) {
                invalid = error.code() == "DOWNLOAD_PIN";
            }

            check(invalid, "invalid SHA path");
        }

        const auto collision = scratch / "collision";
        const auto occupied = android_asset_path(collision, sha);
        bool refused = false;
        try {
            install_android_java(collision, pin, false, 0, [&](const auto &, const auto &sink) {
                sink(bytes);
                std::ofstream(occupied) << "foreign";
            });
        } catch (const VoyemuError &) {
            refused = true;
        }

        check(refused && sha256_file(occupied) == sha256_bytes("foreign"),
              "never replace a racing writer");
        std::atomic<int> requests = 0;
        const auto run = [&] {
            return install_android_java(unpublished, pin, false, 0,
                                        [&](const auto &, const auto &sink) {
                                            ++requests;
                                            sink(bytes);
                                        });
        };
        auto a = std::async(std::launch::async, run);
        auto b = std::async(std::launch::async, run);
        check(a.get() == b.get() && requests == 1 &&
                      sha256_file(android_asset_path(unpublished, sha)) == sha,
              "two installers publish once");
        std::cout << "PASS flat, path, local, interruption and concurrency\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';

        return 1;
    }
}

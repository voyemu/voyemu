#include "java_runtime.hpp"
#include "e2fs_helper.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <miniz.h>
#include <string_view>
using namespace voyemu;

namespace {
void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string runtime_archive(std::string_view java_name) {
    mz_zip_archive archive{};

    check(mz_zip_writer_init_heap(&archive, 0, 0), "runtime fixture ZIP initialization");
    struct Writer {
        mz_zip_archive &archive;

        ~Writer() {
            mz_zip_writer_end(&archive);
        }
    } writer{archive};

    const std::string java_path = "java-runtime/bin/" + std::string(java_name);
    const std::string release = "JAVA_VERSION=\"25.0.5\"\n";
    const std::string runtime = "runtime\n";
    check(mz_zip_writer_add_mem(&archive, "java-runtime/bin/", nullptr, 0,
                                MZ_DEFAULT_COMPRESSION) &&
                  mz_zip_writer_add_mem(&archive, java_path.c_str(), runtime.data(), runtime.size(),
                                        MZ_DEFAULT_COMPRESSION) &&
                  mz_zip_writer_add_mem(&archive, "java-runtime/release", release.data(),
                                        release.size(), MZ_DEFAULT_COMPRESSION),
          "runtime fixture ZIP entries");

    for (const char *file : {"java-runtime/lib/modules", "java-runtime/lib/server/libjvm.so"}) {
        check(mz_zip_writer_add_mem(&archive, file, runtime.data(), runtime.size(),
                                    MZ_DEFAULT_COMPRESSION),
              "runtime fixture libraries");
    }

    void *data = nullptr;
    std::size_t size = 0;
    check(mz_zip_writer_finalize_heap_archive(&archive, &data, &size),
          "runtime fixture ZIP finalization");
    const std::unique_ptr<void, decltype(&mz_free)> bytes(data, mz_free);

    return std::string(static_cast<const char *>(bytes.get()), size);
}

std::string failure(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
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
        const auto java_name = "java" + std::string(voyemu::os::executable_suffix);
        const auto bytes = runtime_archive(java_name);
        const auto sha = sha256_bytes(bytes);
        const std::string host = e2fs_helper_host();
        const Json pins = {
                {"assets",
                 {{host,
                   {{"url", "https://github.com/voyemu/voyemu/releases/download/java-runtime-0/"
                            "java-runtime-" +
                                    host + ".zip"},
                    {"sha256", sha}}}}}};
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("voyemu-java-runtime-" + random_token());
        ensure_private_directory(scratch);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        } cleanup{scratch};
        int served = 0;
        const DownloadTransport serve = [&](const DownloadPin &pin, const DownloadSink &sink) {
            check(pin.sha256 == sha && pin.url.ends_with("java-runtime-" + host + ".zip"),
                  "the pinned asset of this host is requested");
            ++served;
            sink(bytes);
        };
        // An unpublished asset is an error; nothing is linked on this host.
        const auto unpublished = scratch / "unpublished";
        ensure_private_directory(unpublished);
        const auto absent = failure([&] {
            install_java_runtime(unpublished, pins, false, 0, missing);
        });
        check(absent.starts_with("ASSET_MISSING:"), "an unpublished asset is missing");
        check(!std::filesystem::exists(unpublished / ".local/toolchains" / ("java-runtime-" + sha)),
              "nothing is installed for a missing asset");
        check(failure([&] {
                  install_java_runtime(unpublished, pins, false, 0, unreachable);
              }).starts_with("DOWNLOAD_HTTP: no connection"),
              "a network failure is an error, not a missing asset");
        std::cout << "PASS missing asset\n";

        const auto downloaded = scratch / "downloaded";
        ensure_private_directory(downloaded);
        const auto java = install_java_runtime(downloaded, pins, false, 0, serve);
        check(java == downloaded / ".local/toolchains" / ("java-runtime-" + sha) / "bin" /
                                      java_name &&
                      served == 1,
              "the downloaded runtime is installed by its pin");
        check(sha256_file(java.parent_path().parent_path() / "release") ==
                      sha256_bytes("JAVA_VERSION=\"25.0.5\"\n"),
              "the runtime tree is extracted below its root folder");
        check(install_java_runtime(downloaded, pins, true, 0, missing) == java && served == 1,
              "an installed runtime is reused offline");
        const auto home = java.parent_path().parent_path();
        auto reuse = [&] {
            return install_java_runtime(downloaded, pins, true, 0, missing);
        };

        for (const auto &file : {java, home / "lib/modules", home / "lib/server/libjvm.so"}) {
            std::ofstream(file, std::ios::binary) << "changed\n";
            check(failure(reuse).starts_with("SDK_CACHE:"), "changed Java payload rejected");
            std::ofstream(file, std::ios::binary) << "runtime\n";
        }

        std::filesystem::remove(home / "lib/modules");
        check(failure(reuse).starts_with("SDK_CACHE:"), "missing Java modules rejected");
        std::ofstream(home / "lib/modules", std::ios::binary) << "runtime\n";
        const auto extra = home / "lib/extra.dll";
        std::ofstream(extra) << "unexpected";
        check(failure(reuse).starts_with("SDK_CACHE:"), "extra Java library rejected");
        std::filesystem::remove(extra);
        check(reuse() == java, "restored Java tree works offline");
        const auto blob = tool_file(downloaded, sha);
        std::filesystem::remove(blob);
        check(failure(reuse).starts_with("DOWNLOAD_OFFLINE:") && std::filesystem::exists(java),
              "an installed tree without the archive is unavailable offline");
        std::ofstream(blob, std::ios::binary) << bytes;

        if (!os::host_windows) {
            const auto mode = std::filesystem::status(java).permissions();
            std::filesystem::permissions(java, std::filesystem::perms::owner_read |
                                                       std::filesystem::perms::owner_write);
            check(failure(reuse).starts_with("JAVA_RUNTIME:"), "non-executable Java accepted");
            std::filesystem::permissions(java, mode);
            check(reuse() == java, "restored executable Java rejected");
        }

        std::ofstream(blob, std::ios::binary) << "bad";
        check(!failure(reuse).empty(), "a substituted archive cannot authorize reuse");
        std::cout << "PASS download and pinned offline reuse\n";

        const auto offline = scratch / "offline";
        ensure_private_directory(offline);
        check(!failure([&] {
                   install_java_runtime(offline, pins, true, 0, missing);
               }).empty() &&
                      !std::filesystem::exists(offline / ".local/toolchains" /
                                               ("java-runtime-" + sha)),
              "offline without a cached asset fails");
        std::cout << "PASS offline\n";

        auto tampered = pins;
        tampered["assets"][host]["sha256"] = std::string(64, 'a');
        const auto foreign = scratch / "foreign";
        ensure_private_directory(foreign);
        check(!failure([&] {
                   install_java_runtime(foreign, tampered, false, 0, serve);
               }).empty() &&
                      !std::filesystem::exists(foreign / ".local/toolchains" /
                                               ("java-runtime-" + std::string(64, 'a'))),
              "a download that differs from the pin is rejected");
        std::cout << "PASS tampered download\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';

        return 1;
    }
}

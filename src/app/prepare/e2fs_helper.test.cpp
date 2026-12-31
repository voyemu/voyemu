#include "e2fs_helper.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "toolchain_manifest.hpp"
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
using namespace voyemu;
namespace {
void check(bool value, const std::string &label) {
    if (!value) {
        throw std::runtime_error("check failed: " + label);
    }
}

std::string text(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary);

    out << bytes;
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

// Usage: e2fs_helper_test <project root>
int main(int argc, char **argv) {
    try {
        check(argc == 2 && std::filesystem::is_directory(argv[1]), "project root argument");
        const auto &helpers = embedded_toolchain_manifest().at("e2fsprogs").at("helpers");

        for (const auto *host : {"darwin-arm64", "linux-x64", "win32-x64"}) {
            for (const auto *name : {"api30-root-layout", "offline-system"}) {
                const auto &pin = helpers.at(host).at(name);
                check(pin.at("url").get<std::string>().ends_with(std::string("/") + name + "-" +
                                                                 host) &&
                              pin.at("sha256").get<std::string>().size() == 64,
                      std::string("release asset pin ") + name + " " + host);
            }
        }

        // The helper scratch lives in the runner's private TMPDIR, never in the checkout.
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("e2fs-helper-test-" + random_token());
        ensure_private_directory(scratch);
        const std::string bytes = "#!/bin/sh\necho pinned helper\n";
        write(scratch / "fixture", bytes);
        const auto sha = sha256_file(scratch / "fixture");
        const Json fixture = {{e2fs_helper_host(),
                               {{"api30-root-layout",
                                 {{"url", "https://example.invalid/helper"}, {"sha256", sha}}}}}};
        check(failure([&] {
                  install_e2fs_helper(scratch, fixture, "api30-root-layout", true, 0);
              }).starts_with("DOWNLOAD_OFFLINE:"),
              "missing download is reported offline");
        int transfers = 0;
        const auto helper = install_e2fs_helper(scratch, fixture, "api30-root-layout", false, 0,
                                                [&](const DownloadPin &, const DownloadSink &sink) {
                                                    ++transfers;
                                                    sink(bytes);
                                                });
        check(helper == scratch / ".local/toolchains" /
                                      ("e2fs-" + sha + std::string(os::executable_suffix)) &&
                      transfers == 1 && text(helper) == bytes &&
                      std::filesystem::hard_link_count(helper) == 1 &&
                      !std::filesystem::exists(tool_file(scratch, sha)) &&
                      !std::filesystem::exists(scratch / ".local/toolchains/downloads"),
              "one executable per helper pin");

        // Windows has no executable permission bit.
        if (!voyemu::os::host_windows) {
            check((std::filesystem::status(helper).permissions() &
                   std::filesystem::perms::owner_exec) == std::filesystem::perms::owner_exec,
                  "installed helper is executable");
            std::filesystem::permissions(helper, std::filesystem::perms::all);
            check(!failure([&] {
                       install_e2fs_helper(scratch, fixture, "api30-root-layout", true, 0);
                   }).empty() &&
                          std::filesystem::status(helper).permissions() ==
                                  std::filesystem::perms::all,
                  "unsafe helper rejected without repair");
            std::filesystem::permissions(helper, std::filesystem::perms::owner_all);
        }

        check(install_e2fs_helper(scratch, fixture, "api30-root-layout", true, 0) == helper,
              "installed helper reused");
        write(helper, bytes + "changed");
        check(failure([&] {
                  install_e2fs_helper(scratch, fixture, "api30-root-layout", true, 0);
              }).starts_with("E2FS_HELPER:"),
              "changed installed helper rejected");
        std::filesystem::remove(helper);
        check(failure([&] {
                  install_e2fs_helper(scratch, fixture, "api30-root-layout", false, 0,
                                      [&](const DownloadPin &, const DownloadSink &sink) {
                                          sink(bytes + "changed");
                                      });
              }).starts_with("DOWNLOAD_"),
              "changed download rejected");
        check(!std::filesystem::exists(helper), "rejected download installs nothing");
        check(failure([&] {
                  install_e2fs_helper(scratch, fixture, "api30-root-layout", false, 0, missing);
              }).starts_with("ASSET_MISSING:") &&
                      !std::filesystem::exists(helper),
              "an unpublished release asset is missing; nothing is built");
        check(failure([&] {
                  install_e2fs_helper(scratch, fixture, "api30-root-layout", false, 0, unreachable);
              }).starts_with("DOWNLOAD_HTTP: no connection") &&
                      !std::filesystem::exists(helper),
              "a network failure keeps its error");
        std::filesystem::remove_all(scratch);
        std::cout << "e2fsprogs helper installation passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

#include "pinned_asset.hpp"
#include "model.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "process.hpp"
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

std::string failure(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &error) {
        return error.what();
    }

    return {};
}

void write(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary);

    out << bytes;
}

std::string text(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
} // namespace

int main(int argc, char **) {
    try {
        check(argc == 1, "usage: no arguments");
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("voyemu-pinned-asset-" + random_token());
        ensure_private_directory(scratch);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        } cleanup{scratch};
        const std::string bytes = "pinned asset\n";
        const DownloadPin pin{"https://github.com/voyemu/voyemu-deps/releases/download/x-0/asset",
                              sha256_bytes(bytes), 1024};
        int served = 0;
        const DownloadTransport serve = [&](const DownloadPin &, const DownloadSink &sink) {
            ++served;
            sink(bytes);
        };
        const DownloadTransport missing = [](const DownloadPin &, const DownloadSink &) {
            throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
        };
        const DownloadTransport unreachable = [](const DownloadPin &, const DownloadSink &) {
            throw os::HttpsFailure(os::HttpsFailure::Kind::unreachable, 0, "fixture");
        };

        // Every asset fails the same way without a cached or local file.
        const auto empty = scratch / "empty";
        check(failure([&] {
                  install_pinned_asset(empty, pin, false, 0, missing);
              }).starts_with("ASSET_MISSING:"),
              "an unpublished asset is ASSET_MISSING");
        check(failure([&] {
                  install_pinned_asset(empty, pin, false, 0, unreachable);
              }).starts_with("DOWNLOAD_HTTP: no connection"),
              "a network failure keeps its error");
        check(failure([&] {
                  install_pinned_asset(empty, pin, true, 0, serve);
              }).starts_with("DOWNLOAD_OFFLINE:") &&
                      served == 0,
              "offline without a cached asset is DOWNLOAD_OFFLINE");
        check(!std::filesystem::exists(pinned_asset_cache(empty) / (pin.sha256 + ".blob")),
              "a failed installation caches nothing");
        std::cout << "PASS missing\n";

        // The cache is keyed by the SHA-256 of the asset and serves offline.
        const auto downloaded = scratch / "downloaded";
        const auto blob = install_pinned_asset(downloaded, pin, false, 0, serve);
        check(blob == pinned_asset_cache(downloaded) / (pin.sha256 + ".blob") && served == 1 &&
                      text(blob) == bytes,
              "the downloaded asset is cached by its SHA-256");
        check(install_pinned_asset(downloaded, pin, true, 0, missing) == blob && served == 1,
              "a cached asset is used offline");
        auto other = pin;
        other.url = "https://github.com/voyemu/voyemu-deps/releases/download/x-1/renamed";
        check(install_pinned_asset(downloaded, other, true, 0, missing) == blob,
              "the cache key is the SHA-256, not the URL");
        std::cout << "PASS cache\n";

        // A source checkout supplies its locally built assets by a checksum list in the sha256sum
        // format, with paths relative to its root.
        const auto local = scratch / "local";
        const auto list = local / std::string(local_asset_list);
        ensure_private_directory(local / "out");
        ensure_private_directory(list.parent_path());
        write(local / "out/asset", bytes);
        write(local / "out/other", "other\n");
        write(list, sha256_bytes("other\n") + "  out/other\n" + pin.sha256 + " *out/asset\n");
        check(failure([&] {
                  install_pinned_asset(local, pin, true, 0, missing);
              }).starts_with("DOWNLOAD_OFFLINE:"),
              "an installation without src/ takes no local asset");
        ensure_private_directory(local / "profiles");
        ensure_private_directory(local / "src/app");
        const auto installed = install_pinned_asset(local, pin, true, 0, missing);
        check(installed == pinned_asset_cache(local) / (pin.sha256 + ".blob") &&
                      text(installed) == bytes,
              "a local asset is installed by its SHA-256 without a download, offline too");
        std::filesystem::remove(installed);
        check(install_pinned_asset(local, pin, false, 0, missing) == installed,
              "a local asset takes precedence over an unpublished release");
        std::filesystem::remove(installed);
        write(local / "out/asset", bytes + "changed");
        check(failure([&] {
                  install_pinned_asset(local, pin, false, 0, serve);
              }).starts_with("ASSET_LOCAL:") &&
                      !std::filesystem::exists(installed),
              "a local asset that differs from its SHA-256 is rejected");
        write(list, "not a checksum line\n");
        check(failure([&] {
                  install_pinned_asset(local, pin, false, 0, serve);
              }).starts_with("ASSET_LOCAL:"),
              "a malformed checksum list is rejected");
        write(list, sha256_bytes("other\n") + "  out/other\n");
        const auto fallback = install_pinned_asset(local, pin, false, 0, serve);
        check(fallback == installed && text(fallback) == bytes,
              "a list without the SHA-256 leaves the download");
        std::cout << "PASS local asset\n";

        write(list, sha256_bytes("other\n") + "  out/other\n" + pin.sha256 + "  out/asset\n");
        Json receipt = Json::object();
        {
            LocalAssetUse use(local);
            use.save(receipt);
            check(receipt.empty(), "listing an unused pin does not mark a preparation");
            check(install_pinned_asset(local, pin, true, 0, missing) == installed,
                  "a cached asset is used offline");
            use.save(receipt);
        }
        check(receipt.at("unpublished_assets") == Json::array({pin.sha256}),
              "only the consumed pin is attributed, including on a cache hit");
        write(list, "");
        Json published = Json::object();
        LocalAssetUse reuse(local);
        reuse.retain(receipt);
        reuse.save(published);
        check(published == receipt, "reuse preserves the receipt without consulting the index");
        std::cout << "PASS unpublished assets\n";

        const char *option = "VOYEMU_UPGRADE_PUBLISHED_ONLY";
        check(os::set_environment_variable(option, "") && !upgrade_refuses_unpublished_assets(),
              "strict mode is off by default");
        reuse.refuse_unpublished_upgrade("fixture");

        if (os::export_empty_for_test(option)) {
            check(!upgrade_refuses_unpublished_assets(), "empty option enables strict mode");
        }

        check(os::set_environment_variable(option, "0") && !upgrade_refuses_unpublished_assets(),
              "zero enables strict mode");
        reuse.refuse_unpublished_upgrade("fixture");

        for (const auto *value : {"1", "yes", "00"}) {
            check(os::set_environment_variable(option, value) &&
                          upgrade_refuses_unpublished_assets(),
                  "nonzero option must enable strict mode");
            check(failure([&] {
                      reuse.refuse_unpublished_upgrade("fixture");
                  }).starts_with("ASSET_UNPUBLISHED:"),
                  "strict mode accepted inherited local provenance");
            LocalAssetUse clean(local);
            clean.refuse_unpublished_upgrade("fixture");
        }

        write(list, pin.sha256 + "  out/asset\n");
        check(failure([&] {
                  LocalAssetUse use(local);
                  install_pinned_asset(local, pin, true, 0, missing);
                  use.refuse_unpublished_upgrade("fixture");
              }).starts_with("ASSET_UNPUBLISHED:"),
              "strict mode accepted newly used local provenance on a cache hit");
        check(os::set_environment_variable(option, ""), "cannot reset upgrade mode");
        reuse.refuse_unpublished_upgrade("fixture");
        Json retained = Json::object();
        reuse.save(retained);
        check(retained == receipt, "strict mode lost local provenance");
        std::cout << "PASS strict upgrade mode\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << error.what() << '\n';

        return 1;
    }
}

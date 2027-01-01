#include "pinned_asset.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "process.hpp"
#include "toolchain_manifest.hpp"
#include <cstdlib>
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
        check(!std::filesystem::exists(tool_file(empty, pin.sha256)),
              "a failed installation caches nothing");
        std::cout << "PASS missing\n";

        // The cache is keyed by the SHA-256 of the asset and serves offline.
        const auto length = scratch.native().size();
        const auto deep = scratch / std::string(length < 100 ? 100 - length : 1, 'c');
        ensure_private_directory(deep);
        const auto downloaded = deep / "downloaded";
        const auto blob = install_pinned_asset(downloaded, pin, false, 0, serve);
        check(blob == tool_file(downloaded, pin.sha256) && served == 1 && text(blob) == bytes,
              "the downloaded asset is cached by its SHA-256");
        check(install_pinned_asset(downloaded, pin, true, 0, missing) == blob && served == 1,
              "a cached asset is used offline");
        auto other = pin;
        other.url = "https://github.com/voyemu/voyemu-deps/releases/download/x-1/renamed";
        check(install_pinned_asset(downloaded, other, true, 0, missing) == blob,
              "the cache key is the SHA-256, not the URL");
        std::cout << "PASS cache\n";

        for (const auto first :
             {ToolFile::archive, ToolFile::source, ToolFile::component_source, ToolFile::jar,
              ToolFile::platform, ToolFile::module, ToolFile::observer, ToolFile::license}) {
            const auto root = scratch / std::to_string(static_cast<int>(first));
            const auto file = download_tool(pin, root, false, 0, serve, first, bytes.size()).file;
            const auto calls = served;

            if (!os::host_windows && (first == ToolFile::source || first == ToolFile::module ||
                                      first == ToolFile::license)) {
                using P = std::filesystem::perms;
                const auto original = std::filesystem::status(file).permissions();
                const auto shared = original | P::group_read | P::others_read;
                std::filesystem::permissions(file, shared);
                const auto rejected = [&] {
                    return !failure([&] {
                                download_tool(pin, root, true, 0, serve, first);
                            }).empty();
                };
                check(rejected() == (first != ToolFile::source), "only headers allow 0644");

                for (const auto mode :
                     {P::all, shared | P::group_write, original | P::owner_exec}) {
                    std::filesystem::permissions(file, mode);
                    check(rejected() && std::filesystem::status(file).permissions() == mode &&
                                  text(file) == bytes && served == calls,
                          "unsafe cache entry accepted or repaired");
                }

                std::filesystem::permissions(file, original);
            }

            for (const auto second :
                 {ToolFile::jar, ToolFile::platform, ToolFile::archive, ToolFile::component_source,
                  ToolFile::source, ToolFile::module, ToolFile::e2fs, ToolFile::observer,
                  ToolFile::license}) {
                const auto target = tool_file(root, pin.sha256, second);

                if (target == file) {
                    check(download_tool(pin, root, true, 0, serve, second, bytes.size()).cached,
                          "compatible role must reuse the original offline");
                } else {
                    check(failure([&] {
                              download_tool(pin, root, false, 0, serve, second, bytes.size());
                          }).starts_with("DOWNLOAD_CACHE:") &&
                                  !std::filesystem::exists(target),
                          "incompatible role must not publish");
                }

                check(served == calls && text(file) == bytes &&
                              std::filesystem::hard_link_count(file) == 1,
                      "no transfer, alias or replacement for another role");
            }
        }

        if (!os::host_windows) {
            std::filesystem::permissions(blob, std::filesystem::perms::all);
            check(failure([&] {
                      install_pinned_asset(downloaded, pin, true, 0, missing);
                  }).starts_with("DOWNLOAD_CACHE:") &&
                          std::filesystem::status(blob).permissions() ==
                                  std::filesystem::perms::all,
                  "unsafe archive mode rejected without repair");
        }

        const auto claimed = deep / "claimed";
        const auto store = pinned_asset_cache(claimed);
        const auto claim = store / (".publish-" + pin.sha256);
        ensure_private_directory(claim);
        const auto name = claim / blob.filename();
        check(name.native().size() >= 260, "exercise a marker beyond MAX_PATH");
        const auto marker = os::filesystem_call_path(name);
        const auto calls = served;
        write(marker, "foreign");
        const auto target = store / blob.filename();
        check_tool_address(claimed, pin.sha256, target);
        const auto alias = claimed / "alias";
        std::filesystem::create_hard_link(marker, alias);
        const auto reject_marker = [&] {
            check(failure([&] {
                      check_tool_address(claimed, pin.sha256, target);
                  }).starts_with("DOWNLOAD_CACHE: conflicting publication") &&
                          text(marker) == "foreign",
                  "unsafe matching claim preserved and refused");
        };
        reject_marker();
        std::filesystem::remove(alias);
        write(claim / "extra", "extra");
        reject_marker();
        std::filesystem::remove(claim / "extra");
        check_tool_address(claimed, pin.sha256, target);
        const auto refuse = [&] {
            check(failure([&] {
                      download_tool(pin, claimed, false, 0, serve, ToolFile::jar);
                  }).starts_with("DOWNLOAD_CACHE:") &&
                          !std::filesystem::exists(store / "download.lock") && served == calls,
                  "foreign address refused before locking or transfer");
        };
        refuse();
        check(text(marker) == "foreign", "foreign claim preserved");
        std::filesystem::rename(marker, store / ("direct-" + pin.sha256 + ".sha256"));
        std::filesystem::remove(claim);
        refuse();
        const auto guarded = scratch / "guarded";
        const auto writer = pinned_asset_cache(guarded) / "download.lock";
        const auto archive = tool_file(guarded, pin.sha256);
        ensure_private_directory(writer.parent_path());
        write(writer, "foreign data");
        const auto reject_lock = [&] {
            check(!failure([&] {
                       download_tool(pin, guarded, false, 0, serve);
                   }).empty() &&
                          !std::filesystem::exists(archive) && served == calls,
                  "invalid writer lock allowed transfer");
        };
        reject_lock();
        check(text(writer) == "foreign data", "nonempty lock truncated");
        write(writer, "");

        if (!os::host_windows) {
            std::filesystem::permissions(writer, std::filesystem::perms::all);
            reject_lock();
            std::filesystem::permissions(writer, std::filesystem::perms::owner_read |
                                                         std::filesystem::perms::owner_write);
        }

        std::filesystem::create_hard_link(writer, guarded / "second");
        reject_lock();
        std::filesystem::remove(writer);
        check(!failure([&] {
                   download_tool(pin, guarded, false, 0,
                                 [&](const DownloadPin &, const DownloadSink &sink) {
                                     sink(bytes);
                                     std::filesystem::rename(writer, guarded / "displaced");
                                     write(writer, "");
                                 });
               }).empty() &&
                      !std::filesystem::exists(archive),
              "replaced writer lock allowed publication");
        std::cout << "PASS role conflicts, writer lock and archive mode\n";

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
        check(installed == tool_file(local, pin.sha256) && text(installed) == bytes,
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

        // Keep ordinary files short while both names of the claim marker exceed MAX_PATH.
        {
            const auto units = scratch.u16string().size();
            const auto root = scratch / std::string(units < 135 ? 135 - units : 1, 'l');
            ensure_private_directory(root);
            const auto archive = tool_file(root, pin.sha256);
            const auto published_claim = archive.parent_path() / (".publish-" + pin.sha256);
            const auto tmp = root / ".local/work/tmp";
            const auto *work = std::getenv("VOYEMU_WORK_DIR");
            const std::string previous = work ? work : "";
            check(os::set_environment_variable("VOYEMU_WORK_DIR", ""), "use local staging");
            std::filesystem::path stage;
            const DownloadTransport observe = [&](const DownloadPin &request,
                                                  const DownloadSink &sink) {
                const std::filesystem::directory_iterator end;
                const auto staging = std::filesystem::directory_iterator(tmp);
                check(staging != end, "missing asset stage");
                stage = staging->path();
                const auto entry = std::filesystem::directory_iterator(stage);
                check(entry != end, "missing temporary download");
                const auto part = entry->path();
                check(part.filename().string().starts_with(".part-") &&
                              part.u16string().size() < 260 && archive.u16string().size() < 260 &&
                              published_claim.u16string().size() < 248 &&
                              (stage / "claim").u16string().size() < 248 &&
                              (published_claim / archive.filename()).u16string().size() > 260 &&
                              (stage / "claim" / archive.filename()).u16string().size() > 260,
                      "only claim markers should exceed MAX_PATH");
                serve(request, sink);
            };
            const auto retired = [&] {
                return !std::filesystem::exists(os::filesystem_call_path(published_claim)) &&
                       !std::filesystem::exists(os::filesystem_call_path(stage / "claim")) &&
                       std::filesystem::is_empty(tmp);
            };
            const auto before_served = served;
            const auto published = download_tool(pin, root, false, 0, observe);
            check(!published.cached && published.file == archive && text(archive) == bytes &&
                          served == before_served + 1 && retired(),
                  "long-path publication differs");
            const auto again = download_tool(pin, root, true, 0, serve);
            check(again.file == published.file && again.cached && served == before_served + 1 &&
                          text(archive) == bytes && retired(),
                  "cached long-path reuse recreated or redownloaded the claim");
            check(os::set_environment_variable("VOYEMU_WORK_DIR", previous), "restore workspace");
        }
        std::cout << "PASS long-path claim retirement\n";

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

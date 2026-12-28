#include "pinned_asset.hpp"
#include "check.hpp"
#include "logging.hpp"
#include "model.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "project_files.hpp"
#include <cstdlib>
#include <fstream>
#include <optional>
#include <set>
#include <string>
namespace voyemu {
namespace {
std::filesystem::path utf8_path(std::string_view text) {
    return std::u8string(text.begin(), text.end());
}

// The SHA-256 and file of each line of the local asset list of the source checkout root.
std::vector<std::pair<std::string, std::filesystem::path>>
local_assets(const std::filesystem::path &root) {
    std::vector<std::pair<std::string, std::filesystem::path>> assets;
    const auto list = root / utf8_path(local_asset_list);

    if (!project_source_checkout(root) || !std::filesystem::exists(list)) {
        return assets;
    }

    std::ifstream in(list, std::ios::binary);

    if (!in) {
        throw VoyemuError("ASSET_LOCAL", "local asset list cannot be read: " + list.string());
    }

    // Lines of sha256sum: the SHA-256, a space, a space or the binary marker *, the file.
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        if (line.empty()) {
            continue;
        }

        if (line.size() < 67 || !sha256_text(line.substr(0, 64)) || line[64] != ' ' ||
            (line[65] != ' ' && line[65] != '*')) {
            throw VoyemuError("ASSET_LOCAL",
                              "local asset list line is not in the format of sha256sum: " +
                                      list.string());
        }

        assets.emplace_back(line.substr(0, 64),
                            root / utf8_path(std::string_view(line).substr(66)));
    }

    return assets;
}

// The local file that the local asset list of root names for sha256, if any.
std::optional<std::filesystem::path> local_asset(const std::filesystem::path &root,
                                                 std::string_view sha256) {
    for (const auto &[sha, file] : local_assets(root)) {
        if (sha == sha256) {
            return file;
        }
    }

    return std::nullopt;
}

thread_local LocalAssetUse *current_use = nullptr;
} // namespace

std::filesystem::path pinned_asset_cache(const std::filesystem::path &root) {
    return root / ".local/toolchains/downloads/assets";
}

std::filesystem::path install_pinned_asset(const std::filesystem::path &root,
                                           const DownloadPin &pin, bool offline,
                                           std::uint64_t reserve,
                                           const DownloadTransport &transport) {
    const auto cache = pinned_asset_cache(root), blob = cache / (pin.sha256 + ".blob");

    if (!std::filesystem::exists(std::filesystem::symlink_status(blob)) &&
        sha256_text(pin.sha256)) {
        if (const auto local = local_asset(root, pin.sha256)) {
            // A developer build of the asset enters the cache only with the bytes of the pin.
            if (!std::filesystem::is_regular_file(*local) ||
                std::filesystem::file_size(*local) > pin.maximum_bytes) {
                throw VoyemuError("ASSET_LOCAL",
                                  "local asset is not a bounded ordinary file: " + local->string());
            }

            ensure_private_directory(cache);
            const auto temporary = cache / (".part-" + random_token());
            struct Cleanup {
                std::filesystem::path path;

                ~Cleanup() {
                    std::error_code ignored;
                    std::filesystem::remove(path, ignored);
                }
            } cleanup{temporary};
            std::filesystem::copy_file(*local, temporary);

            if (sha256_file(temporary) != pin.sha256) {
                throw VoyemuError("ASSET_LOCAL",
                                  "local asset differs from its SHA-256: " + local->string());
            }

            std::filesystem::rename(temporary, blob);
            auto names = download_names(pin);
            names["path"] = local->string();
            progress::report("asset_local", names);
            logging::write(logging::Level::info, "download", "local asset installed",
                           {{"file", local->string()}, {"sha256", pin.sha256}});
        }
    }

    try {
        const auto file = download_pinned(pin, cache, offline, reserve, transport).file;
        record_local_asset_use(root, pin.sha256);

        return file;
    } catch (const DownloadHttpError &error) {
        if (error.status() != 404) {
            throw;
        }

        auto names = download_names(pin);
        names["url"] = pin.url;

        throw cli::LocalizedError("ASSET_MISSING", "error.asset_missing", progress::named(names));
    }
}

LocalAssetUse::LocalAssetUse(const std::filesystem::path &root)
    : root_(root), previous_(current_use) {
    current_use = this;
}

LocalAssetUse::~LocalAssetUse() {
    current_use = previous_;
}

void LocalAssetUse::retain(const Json &receipt) {
    if (!receipt.contains("unpublished_assets")) {
        return;
    }

    const auto &pins = receipt.at("unpublished_assets");
    const Check require{"ASSET_LOCAL"};
    require(pins.is_array() && !pins.empty(), "invalid unpublished asset provenance");

    for (const auto &pin : pins) {
        require(pin.is_string() && sha256_text(pin.get_ref<const std::string &>()),
                "invalid unpublished asset pin");
        used_.insert(pin.get_ref<const std::string &>());
    }
}

void LocalAssetUse::save(Json &receipt) const {
    if (!used_.empty()) {
        receipt["unpublished_assets"] = used_;
    }
}

void record_local_asset_use(const std::filesystem::path &root, std::string_view sha) {
    if (current_use && current_use->root_ == root && local_asset(root, sha)) {
        current_use->used_.emplace(sha);
    }
}

bool upgrade_refuses_unpublished_assets() {
    const char *const requested = std::getenv("VOYEMU_UPGRADE_PUBLISHED_ONLY");

    return requested != nullptr && *requested != '\0' && std::string_view(requested) != "0";
}

void LocalAssetUse::refuse_unpublished_upgrade(std::string_view operation) const {
    if (!used_.empty() && upgrade_refuses_unpublished_assets()) {
        throw VoyemuError("ASSET_UNPUBLISHED",
                          std::string(operation) +
                                  " would keep locally built assets that CI has not published");
    }
}
} // namespace voyemu

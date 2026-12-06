#include "update_image.hpp"
#include "check.hpp"
#include "disk_space.hpp"
#include "error.hpp"
#include "ordinary_path.hpp"
#include "os/fs.hpp"
#include "pinned_update_source.hpp"
#include "process.hpp"
#include "qnx_update.hpp"
#include "update_image_zip_recipe.hpp"
#include <array>
namespace voyemu {
namespace {
constexpr CodeCheck need{"invalid update image"};

void ordinary(const std::filesystem::path &file) {
    ordinary_path(file, need, PathForm::Normalized, "UPDATE_IMAGE_PATH", "UPDATE_IMAGE_LINK");
}

void space(const std::filesystem::path &directory, std::uint64_t reserve) {
    require_disk_space("UPDATE_IMAGE_DISK_RESERVE", directory, 0, reserve);
}
} // namespace

Json import_android_update_image(const std::filesystem::path &file, std::string_view archive_sha256,
                                 const Json &originals, const std::filesystem::path &output,
                                 std::uint64_t reserve,
                                 const std::function<void(std::uint64_t)> &advance) {
    PinnedUpdateSource source(file, std::string(archive_sha256));

    return import_android_update_image(source, originals, output, reserve, advance);
}

Json import_android_update_image(PinnedUpdateSource &source, const Json &originals,
                                 const std::filesystem::path &output, std::uint64_t reserve,
                                 const std::function<void(std::uint64_t)> &advance) {
    ordinary(output);
    need(originals.is_object() && originals.size() == 1, "UPDATE_IMAGE_PINS");
    need(!std::filesystem::exists(output) && std::filesystem::is_directory(output.parent_path()),
         "UPDATE_IMAGE_FRESH_OUTPUT");
    const auto inventory = source.inventory();
    const std::string_view role = originals.begin().key();
    need(role == "la_system.img" || role == "la_vendor.img" || role == "la_resc.img",
         "UPDATE_IMAGE_ROLE");
    const auto recipe = update_image_zip_recipe(originals, std::array{role}, inventory, reserve,
                                                "UPDATE_IMAGE_", need.message);
    const auto &entries = recipe.entries;

    require_disk_space("UPDATE_IMAGE_DISK_PREFLIGHT", output.parent_path(),
                       recipe.required_bytes - reserve, reserve);
    need(std::filesystem::create_directory(output), "UPDATE_IMAGE_CREATE");
    ensure_private_directory(output);
    const auto stage = output / (".stage-" + random_token());
    std::filesystem::create_directory(stage);
    bool published = false;
    struct Cleanup {
        std::filesystem::path output;
        bool &published;

        ~Cleanup() {
            if (!published) {
                std::error_code error;
                std::filesystem::remove_all(output, error);
            }
        }
    } cleanup{output, published};
    Json records = Json::object();

    for (auto item = originals.begin(); item != originals.end(); ++item) {
        const auto &definition = item.value();
        const auto &update = definition.at("update");

        if (update.at("kind") == "zero-base-zstd-segments") {
            std::vector<ZipTreeEntry> parts;
            unsigned index = 0;

            for (const auto &name : update.at("entries")) {
                const auto value = name.get<std::string>();
                parts.push_back({value, stage / (item.key() + ".patch" + std::to_string(index++)),
                                 entries.at(value).bytes});
            }

            source.extract_tree(parts, reserve);
            std::vector<QnxUpdateSegment> segments;

            for (unsigned segment = 0; segment < parts.size(); ++segment) {
                segments.push_back({parts[segment].output, sha256_file(parts[segment].output),
                                    update.at("segment_bytes").at(segment).get<std::uint64_t>(),
                                    segment});
            }

            const auto bytes = definition.at("bytes").get<std::uint64_t>();
            const auto image_pin = definition.at("sha256").get<std::string>();
            restore_qnx_zero_base_segments(segments, bytes, image_pin, output / item.key(),
                                           advance);

            for (const auto &segment : segments) {
                std::filesystem::remove(segment.patch);
            }

            records[item.key()] = {{"file", item.key()},
                                   {"bytes", bytes},
                                   {"sha256", image_pin},
                                   {"source", "owner-update"},
                                   {"update", update}};
            space(output, reserve);
            continue;
        }

        const auto patch = stage / (item.key() + ".stream");
        std::vector<ZipExtraction> fragments;
        std::uint64_t stream_bytes = 0;

        for (const auto &name : update.at("entries")) {
            const auto value = name.get<std::string>();
            fragments.push_back({value, stream_bytes, entries.at(value).bytes});
            stream_bytes += entries.at(value).bytes;
        }

        source.extract_members(fragments, patch, stream_bytes, reserve);
        const auto target = output / item.key();
        const auto bytes = definition.at("bytes").get<std::uint64_t>();
        const auto image_pin = definition.at("sha256").get<std::string>();

        if (update.at("kind") == "raw") {
            need(std::filesystem::file_size(patch) == bytes && sha256_file(patch) == image_pin,
                 "UPDATE_IMAGE_RAW_SHA");
            std::filesystem::rename(patch, target);
        } else {
            restore_qnx_zero_base_patch(patch, sha256_file(patch), bytes, image_pin, target);
            std::filesystem::remove(patch);
        }

        if (advance) {
            advance(bytes);
        }

        records[item.key()] = {{"file", item.key()},
                               {"bytes", bytes},
                               {"sha256", image_pin},
                               {"source", "owner-update"},
                               {"update", update}};
        space(output, reserve);
    }

    source.unchanged();
    std::filesystem::remove(stage);
    Json receipt = {{"schema", 1},
                    {"kind", "native-android-update-import"},
                    {"originals", records},
                    {"vehicle_modified", false},
                    {"guest_started", false},
                    {"native", true}};
    receipt.update(source.provenance());
    write_private_json(output / "update-import.json", receipt);
    published = true;

    return receipt;
}
} // namespace voyemu

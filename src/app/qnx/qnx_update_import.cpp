#include "qnx_update_import.hpp"
#include "check.hpp"
#include "disk_space.hpp"
#include "error.hpp"
#include "interruption.hpp"
#include "ordinary_path.hpp"
#include "os/fs.hpp"
#include "pinned_update_source.hpp"
#include "process.hpp"
#include "qnx_update.hpp"
#include "update_image_zip_recipe.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
namespace voyemu {
namespace {
constexpr CodeCheck need{"invalid QNX update import"};

void ordinary(const std::filesystem::path &file) {
    ordinary_path(file, need, PathForm::Normalized, "QNX_IMPORT_PATH", "QNX_IMPORT_LINK");
}

void space(const std::filesystem::path &directory, std::uint64_t reserve) {
    require_disk_space("QNX_IMPORT_DISK_RESERVE", directory, 0, reserve);
}

void append(std::ifstream &source, std::ofstream &output, std::uint64_t bytes,
            const std::filesystem::path &directory, std::uint64_t reserve) {
    std::array<char, 65536> buffer{};
    std::uint64_t copied = 0;

    while (copied < bytes) {
        interruption::check();
        const auto count = static_cast<std::streamsize>(
                std::min<std::uint64_t>(buffer.size(), bytes - copied));
        source.read(buffer.data(), count);
        need(source.gcount() == count, "QNX_IMPORT_SHORT_ENTRY");
        output.write(buffer.data(), count);
        need(bool(output), "QNX_IMPORT_WRITE");
        copied += count;

        if (copied % (64ULL << 20) == 0) {
            space(directory, reserve);
        }
    }

    need(source.peek() == std::char_traits<char>::eof(), "QNX_IMPORT_ENTRY_EXTENT");
}
} // namespace

Json import_qnx_update(const std::filesystem::path &file, std::string_view archive_sha256,
                       const Json &originals, const std::filesystem::path &output,
                       std::uint64_t reserve, const std::function<void(std::uint64_t)> &advance) {
    PinnedUpdateSource source(file, std::string(archive_sha256));

    return import_qnx_update(source, originals, output, reserve, advance);
}

Json import_qnx_update(PinnedUpdateSource &source, const Json &originals,
                       const std::filesystem::path &output, std::uint64_t reserve,
                       const std::function<void(std::uint64_t)> &advance) {
    ordinary(output);
    constexpr std::array<std::string_view, 4> roles{"hyp_la.img", "ifs2_la.img", "system_la.img",
                                                    "ifs2_recovery_la.img"};
    // The profile pins each image; the set is the three images, optionally with the recovery IFS.
    const bool known_roles =
            originals.is_object() && (originals.size() == 3 || originals.size() == 4) &&
            std::ranges::all_of(std::span{roles}.first(originals.size()), [&](auto role) {
                return originals.contains(role);
            });

    if (!known_roles) {
        throw VoyemuError("QNX_IMPORT_PINS",
                          "QNX originals must be hyp_la.img, ifs2_la.img and system_la.img, "
                          "optionally with ifs2_recovery_la.img");
    }

    need(!std::filesystem::exists(output) && std::filesystem::is_directory(output.parent_path()),
         "QNX_IMPORT_FRESH_OUTPUT");
    const auto inventory = source.inventory();
    const auto recipe = update_image_zip_recipe(originals, std::span{roles}.first(originals.size()),
                                                inventory, reserve, "QNX_IMPORT_", need.message);
    const auto &entries = recipe.entries;

    require_disk_space("QNX_IMPORT_DISK_PREFLIGHT", output.parent_path(),
                       recipe.required_bytes - reserve, reserve);
    need(std::filesystem::create_directory(output), "QNX_IMPORT_CREATE");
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
    // Validate and stream the entire selected set in one pass over the pinned ZIP.
    std::map<std::string, std::filesystem::path> staged_entries;
    std::vector<ZipTreeEntry> batch;

    for (const auto &name : recipe.selected) {
        const auto path = stage / ("entry-" + std::to_string(batch.size()));
        staged_entries.emplace(name, path);
        batch.push_back({name, path, entries.at(name).bytes});
    }

    source.extract_tree(batch, reserve);
    const auto materialize_entry = [&](const std::string &name, const std::filesystem::path &path) {
        std::filesystem::rename(staged_entries.at(name), path);
    };
    Json records = Json::object();

    for (auto item = originals.begin(); item != originals.end(); ++item) {
        const auto &definition = item.value();
        const auto &update = definition.at("update");

        if (update.at("kind") == "zero-base-zstd-segments") {
            std::vector<QnxUpdateSegment> segments;
            unsigned index = 0;

            for (const auto &name : update.at("entries")) {
                const auto value = name.get<std::string>();
                const auto part = stage / (item.key() + ".patch" + std::to_string(index));
                materialize_entry(value, part);
                segments.push_back({part, sha256_file(part),
                                    update.at("segment_bytes").at(index).get<std::uint64_t>(),
                                    index});
                ++index;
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
        const auto &names = update.at("entries");

        if (names.size() == 1) {
            materialize_entry(names.front().get<std::string>(), patch);
        } else {
            std::ofstream stream(patch, std::ios::binary);
            need(bool(stream), "QNX_IMPORT_STREAM_OPEN");

            for (const auto &name : names) {
                const auto value = name.get<std::string>();
                const auto &part = staged_entries.at(value);
                std::ifstream input(part, std::ios::binary);
                need(bool(input), "QNX_IMPORT_ENTRY_OPEN");
                append(input, stream, entries.at(value).bytes, stage, reserve);
                input.close();
                std::filesystem::remove(part);
            }

            stream.close();
            need(bool(stream), "QNX_IMPORT_STREAM_CLOSE");
        }

        const auto target = output / item.key();
        const auto bytes = definition.at("bytes").get<std::uint64_t>();
        const auto image_pin = definition.at("sha256").get<std::string>();

        if (update.at("kind") == "raw") {
            need(std::filesystem::file_size(patch) == bytes && sha256_file(patch) == image_pin,
                 "QNX_IMPORT_RAW_SHA");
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
                    {"kind", "native-qnx-update-import"},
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

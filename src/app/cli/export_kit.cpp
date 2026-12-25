#include "export_kit.hpp"
#include "cli_messages.hpp"
#include "core/model.hpp"
#include "core/process.hpp"
#include "core/progress.hpp"
#include "error.hpp"
#include "fetch.hpp"
#include "os/digest.hpp"
#include "os/fs.hpp"
#include "profiles/profile_catalog.hpp"
#include "profiles/profile_originals.hpp"
#include "profiles/qnx_originals_directory.hpp"
#include <cstdio>
#include <memory>
#include <vector>

namespace voyemu {
namespace {
// The hex text of the finished digest.
std::string hex(const std::array<std::uint8_t, 32> &digest) {
    std::string text;

    text.reserve(digest.size() * 2);

    for (const auto byte : digest) {
        text += "0123456789abcdef"[byte >> 4];
        text += "0123456789abcdef"[byte & 15];
    }

    return text;
}

// Reads source once, writes its bytes to target and returns the SHA-256 of what passed through;
// one routine copies, hashes and meters the export of one pinned original.
std::string copy_digest(const std::filesystem::path &source, const std::filesystem::path &target,
                        const std::function<void(std::uint64_t)> &advance, std::uint64_t reserve) {
    if (std::filesystem::space(target.parent_path()).available < reserve) {
        throw cli::LocalizedError("SOURCE_SPACE", "error.space_reserve");
    }

    std::FILE *input = nullptr;

#ifdef _WIN32
    input = _wfsopen(source.wstring().c_str(), L"rb", _SH_DENYWR);
#else
    input = std::fopen(source.string().c_str(), "rb");
#endif

    if (!input) {
        throw VoyemuError("EXPORT_OUTPUT", "export source read failed");
    }

    struct CloseInput {
        std::FILE *file;

        ~CloseInput() {
            std::fclose(file);
        }
    } closed_input{input};

    std::FILE *output = nullptr;

#ifdef _WIN32
    output = _wfsopen(target.wstring().c_str(), L"wb", _SH_DENYWR);
#else
    output = std::fopen(target.string().c_str(), "wb");
#endif

    if (!output) {
        throw VoyemuError("EXPORT_OUTPUT", "export output write failed");
    }

    std::error_code ignored;
    os::Sha256 digest;

    {
        std::vector<char> block(4 << 20);

        while (true) {
            const auto bytes = std::fread(block.data(), 1, block.size(), input);

            if (bytes == 0) {
                break;
            }

            digest.update(block.data(), bytes);

            if (std::fwrite(block.data(), 1, bytes, output) != bytes) {
                std::fclose(output);
                std::filesystem::remove(target, ignored);
                throw VoyemuError("EXPORT_OUTPUT", "export output write failed");
            }

            advance(bytes);
        }

        if (std::ferror(input) || std::fflush(output)) {
            std::fclose(output);
            std::filesystem::remove(target, ignored);
            throw VoyemuError("EXPORT_OUTPUT", "export copy failed");
        }
    }

    // The visible bytes of the staged copy, not a private durable write: the kit stays the
    // user's portable directory, and the caller verifies it whole after publication.
    if (std::fclose(output)) {
        std::filesystem::remove(target, ignored);
        throw VoyemuError("EXPORT_OUTPUT", "export output close failed");
    }

    return hex(digest.finish());
}
} // namespace

Json write_exported_kit(const std::filesystem::path &root, std::string_view profile,
                        const std::filesystem::path &destination, std::uint64_t reserve) {
    if (std::filesystem::weakly_canonical(destination.parent_path()).filename() ==
        std::filesystem::path(destination).filename()) {
        throw VoyemuError("EXPORT_OUTPUT", "kit destination must name a new directory");
    }

    const auto parent = destination.parent_path();

    if (!std::filesystem::is_directory(parent)) {
        throw cli::LocalizedError("EXPORT_OUTPUT", "error.export_parent",
                                  {{"path", parent.string()}});
    }

    // The kit is staged inside its destination directory, so publication is one rename on one
    // volume, and a failure leaves nothing but the staging directory it removes.
    const auto stage = parent / ("." + std::string(profile) + ".export-" + random_token());
    ensure_private_directory(stage);
    std::error_code ignored;

    struct Cleanup {
        std::filesystem::path path;
        std::error_code ignored;

        ~Cleanup() {
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{stage};

    std::uint64_t bytes_copied = 0;
    const auto file = root / "profiles" / std::string(profile) / "profile.json";
    // The profile comes from the authoring directory when the installation has one and from the
    // embedded catalog otherwise, exactly as every other command reads it.
    const auto definition = std::filesystem::exists(file)
                                    ? authoring_profile(root, profile)
                                    : embedded_profile(profile).at("definition");
    const auto inputs = original_input_plan(definition);
    const auto originals = profile_originals_directory(root, profile);
    Json files = Json::array();

    for (const auto &input : inputs) {
        const auto source = originals / input.file;

        if (!std::filesystem::is_regular_file(source)) {
            throw VoyemuError("EXPORT_SOURCE", "export original missing: " + input.file);
        }

        const std::filesystem::path original = input.file;
        ensure_private_directory(stage / "payload" / "originals" / original.parent_path());
        auto meter = std::make_unique<progress::Meter>("export_original",
                                                       progress::Arguments{{"file", input.file}});
        meter->length(std::filesystem::file_size(source));
        const auto digest = copy_digest(
                source, stage / "payload" / "originals" / original,
                [&](std::uint64_t block) {
                    meter->advance(block);
                    bytes_copied += block;
                },
                reserve);
        meter->finish();

        if (digest != input.sha256) {
            throw VoyemuError("EXPORT_SOURCE", "export original differs from its pin");
        }

        files.push_back({{"path", "originals/" + input.file},
                         {"sha256", input.sha256},
                         {"bytes", std::filesystem::file_size(source)},
                         {"role", "android-original"}});
    }

    const auto qnx_definition = root / "profiles" / std::string(profile) / "profile-qnx.json";

    if (std::filesystem::is_regular_file(qnx_definition)) {
        const auto qnx = qnx_originals_directory(root, profile);
        const auto config = read_private_json(qnx_definition, 128 * 1024);

        for (auto it = config.at("originals").begin(); it != config.at("originals").end(); ++it) {
            if (it.value().at("file") != it.key()) {
                throw VoyemuError("EXPORT_PROFILE", "QNX original role must name its file");
            }

            const auto source = qnx / it.key();

            if (!std::filesystem::is_regular_file(source)) {
                throw VoyemuError("EXPORT_SOURCE", "export QNX original missing: " + it.key());
            }

            ensure_private_directory(stage / "payload" / "qnx");
            auto meter = std::make_unique<progress::Meter>("export_qnx",
                                                           progress::Arguments{{"file", it.key()}});
            meter->length(std::filesystem::file_size(source));
            const auto digest = copy_digest(
                    source, stage / "payload" / "qnx" / it.key(),
                    [&](std::uint64_t block) {
                        meter->advance(block);
                        bytes_copied += block;
                    },
                    reserve);
            meter->finish();

            if (digest != it.value().at("sha256").get<std::string>()) {
                throw VoyemuError("EXPORT_SOURCE", "export QNX original differs from its pin");
            }

            files.push_back({{"path", "qnx/" + it.key()},
                             {"sha256", it.value().at("sha256")},
                             {"bytes", std::filesystem::file_size(source)},
                             {"role", "qnx-original"}});
        }
    }

    write_private_json(stage / "fetch.json", {{"schema", 1},
                                              {"profile", std::string(profile)},
                                              {"format", "voyemu-prepared-profile"},
                                              {"files", files}});
    progress::block();
    progress::report("export_publish", {{"files", std::to_string(files.size())}});

    // One exclusive rename publishes the whole kit; nothing else created the destination.
    if (!os::rename_exclusive(stage, destination)) {
        throw VoyemuError("EXPORT_OUTPUT", "exclusive kit publication failed");
    }

    cleanup.path.clear();

    return {{"schema", 1},
            {"profile", std::string(profile)},
            {"kit", destination.string()},
            {"files", files.size()},
            {"bytes", bytes_copied}};
}
} // namespace voyemu

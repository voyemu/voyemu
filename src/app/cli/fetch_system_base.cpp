#include "fetch_system_base.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "ext4_image.hpp"
#include "os/fs.hpp"
#include "process.hpp"
#include "progress.hpp"
#include "system_base.hpp"
#include <fstream>
namespace voyemu {
namespace {
void fail(const std::string &message) {
    throw VoyemuError("SYSTEM_BASE", message);
}
} // namespace

void stage_system_base(const Json &definition, const std::string &profile_name,
                       const std::filesystem::path &image, const std::string &image_sha256,
                       std::string_view source, const std::filesystem::path &staged) {
    const auto declaration = android_system_base(definition);

    if (declaration.is_null()) {
        fail("profile declares no system base");
    }

    progress::block();
    progress::Meter checking("fetch_system_manifest", {{"profile_name", profile_name}});
    std::string digest = image_sha256;
    const auto manifest = system_base_manifest_text(
            read_pinned_ext4_tree(image, image_sha256,
                                  {[&checking](std::uint64_t total) {
                                       checking.length(total);
                                   },
                                   [&checking](std::uint64_t block) {
                                       checking.advance(block);
                                   }},
                                  image_sha256.empty() ? &digest : nullptr));

    // The update archive is pinned by its SHA-256, so only a vehicle can differ from the profile.
    if (sha256_bytes(manifest) != declaration.at("manifest_sha256").get<std::string>()) {
        if (source != "vehicle") {
            fail("fetched system base differs from the profile pin");
        }

        throw cli::LocalizedError("SYSTEM_BASE", "error.system_base_differs",
                                  {{"profile_name", profile_name}});
    }

    checking.finish();
    ensure_private_directory(staged);
    const auto bytes = std::filesystem::file_size(image);
    std::filesystem::rename(image, staged / "system.img");
    {
        std::ofstream out(staged / "manifest.tsv", std::ios::binary);
        out << manifest;

        if (!out) {
            fail("system base manifest write failed");
        }
    }
    write_private_json(staged / "receipt.json",
                       {{"schema", 1},
                        {"source", std::string(source)},
                        {"image_sha256", digest},
                        {"image_bytes", bytes},
                        {"manifest_sha256", declaration.at("manifest_sha256")}});
}

void publish_system_base(const std::filesystem::path &root, std::string_view profile,
                         const Json &definition, const std::filesystem::path &staged,
                         const std::filesystem::path &aside) {
    const auto target = android_system_base_directory(root, profile);

    for (const auto &at : os::ancestors(target)) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
            fail("linked system base rejected");
        }
    }

    const bool retained = std::filesystem::exists(target);
    bool published = false;

    if (retained && !os::rename_exclusive(target, aside)) {
        fail("retained system base cannot move aside");
    }

    try {
        ensure_private_directory(target.parent_path());

        if (!os::rename_exclusive(staged, target)) {
            fail("exclusive system base publication failed");
        }

        published = true;

        if (!resolve_android_system_base(root, profile, definition)) {
            fail("published system base missing");
        }
    } catch (...) {
        std::error_code ignored;

        if (published) {
            std::filesystem::remove_all(target, ignored);
        }

        if (retained) {
            std::filesystem::rename(aside, target, ignored);
        }

        throw;
    }
}
} // namespace voyemu

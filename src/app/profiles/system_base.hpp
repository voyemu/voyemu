#pragma once
#include "check.hpp"
#include "error.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "process.hpp"
#include "profile_identity.hpp"
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <vector>
namespace voyemu {
// android.system_base of profile.json declares that the machine's own system partition becomes the
// base system of the guest instead of the stock SDK system image. It pins the canonical content
// manifest of that partition (path, type, mode, owner, SELinux label, capability, symlink target
// and file SHA-256), so an image fetched from the vehicle and one fetched from the update archive
// are the same base although their bytes differ. removed_services names the car-only init services
// that cannot run on the emulator and are removed from the base copy. platform_certificate_sha256,
// when present, is the SHA-256 of the DER certificate that signs the platform APKs of the vehicle,
// framework-res.apk among them: build signs every APK of the base copy whose only signer it is
// with the Voyemu platform key, which signs the prepared APKs, and keeps every other byte of the
// APK. Returns the declaration, or null when absent.
inline Json android_system_base(const Json &definition) {
    if (!definition.contains("android") || !definition.at("android").contains("system_base")) {
        return Json();
    }

    const auto &declaration = definition.at("android").at("system_base");

    const bool signer = declaration.is_object() &&
                        declaration.contains("platform_certificate_sha256");

    if (!declaration.is_object() || declaration.size() != (signer ? 3U : 2U) ||
        (signer &&
         (!declaration.at("platform_certificate_sha256").is_string() ||
          !sha256_text(declaration.at("platform_certificate_sha256").get<std::string>()))) ||
        !declaration.contains("manifest_sha256") ||
        !declaration.at("manifest_sha256").is_string() ||
        !sha256_text(declaration.at("manifest_sha256").get<std::string>()) ||
        !declaration.contains("removed_services") ||
        !declaration.at("removed_services").is_array() ||
        declaration.at("removed_services").size() > 16) {
        throw VoyemuError("SYSTEM_BASE", "invalid system base declaration");
    }

    std::set<std::string> services;

    for (const auto &service : declaration.at("removed_services")) {
        if (!service.is_string() || service.get<std::string>().empty() ||
            !services.insert(service.get<std::string>()).second) {
            throw VoyemuError("SYSTEM_BASE", "invalid removed service");
        }
    }

    return declaration;
}

// fetch publishes the machine system image here as system.img with receipt.json.
inline std::filesystem::path android_system_base_directory(const std::filesystem::path &root,
                                                           std::string_view profile) {
    if (!root.is_absolute() || !valid_profile_name(profile)) {
        throw VoyemuError("SYSTEM_BASE", "absolute root and valid profile required");
    }

    return root / ".local/profiles" / std::string(profile) / "system-base";
}

// The fetched machine system image, the SHA-256 of its bytes, the manifest pin it carries, the
// init services to remove from its base copy and the platform signer of the vehicle to replace,
// empty when the base keeps its signatures.
struct AndroidSystemBase {
    std::filesystem::path image;
    std::string image_sha256, manifest_sha256;
    std::vector<std::string> removed_services;
    std::string platform_certificate_sha256;
};

// Resolves the declared system base to the image fetch published for profile. The receipt must
// carry the declared manifest pin; the image bytes are checked against the receipt where the image
// is copied. Returns nothing when the profile declares no system base.
inline std::optional<AndroidSystemBase>
resolve_android_system_base(const std::filesystem::path &root, std::string_view profile,
                            const Json &definition) {
    const auto declaration = android_system_base(definition);

    if (declaration.is_null()) {
        return std::nullopt;
    }

    const auto directory = android_system_base_directory(root, profile);
    const auto receipt_file = directory / "receipt.json", image = directory / "system.img";

    for (const auto &path : {receipt_file, image}) {
        for (const auto &at : os::ancestors(path)) {
            if (std::filesystem::is_symlink(std::filesystem::symlink_status(at))) {
                throw VoyemuError("SYSTEM_BASE", "linked system base rejected");
            }
        }

        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
            throw VoyemuError("SYSTEM_BASE", "fetch the machine system base first");
        }
    }

    const auto receipt = read_private_json(receipt_file, 64 * 1024);

    if (!receipt.is_object() || receipt.value("schema", 0) != 1 ||
        !receipt.contains("image_sha256") || !receipt.at("image_sha256").is_string() ||
        !sha256_text(receipt.at("image_sha256").get<std::string>()) ||
        !receipt.contains("image_bytes") || !receipt.at("image_bytes").is_number_unsigned() ||
        !receipt.contains("manifest_sha256") || !receipt.at("manifest_sha256").is_string()) {
        throw VoyemuError("SYSTEM_BASE", "invalid system base receipt");
    }

    if (receipt.at("manifest_sha256") != declaration.at("manifest_sha256")) {
        throw VoyemuError("SYSTEM_BASE", "fetched system base differs from the profile pin");
    }

    if (receipt.at("image_bytes").get<std::uint64_t>() != std::filesystem::file_size(image)) {
        throw VoyemuError("SYSTEM_BASE", "system base image extent differs from its receipt");
    }

    return AndroidSystemBase{image, receipt.at("image_sha256").get<std::string>(),
                             declaration.at("manifest_sha256").get<std::string>(),
                             declaration.at("removed_services").get<std::vector<std::string>>(),
                             declaration.value("platform_certificate_sha256", std::string{})};
}

// The regular files of a fetched base by guest path with their SHA-256, read from the manifest
// fetch published beside its image. The manifest must carry the pin of the profile.
inline std::map<std::string, std::string> android_system_base_files(const AndroidSystemBase &base) {
    const auto file = base.image.parent_path() / "manifest.tsv";

    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) ||
        std::filesystem::file_size(file) > 64ULL << 20) {
        throw VoyemuError("SYSTEM_BASE", "bounded system base manifest required");
    }

    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};

    if (!in.good() && !in.eof()) {
        throw VoyemuError("SYSTEM_BASE", "system base manifest unreadable");
    }

    if (sha256_bytes(text) != base.manifest_sha256) {
        throw VoyemuError("SYSTEM_BASE", "system base manifest differs from the profile pin");
    }

    std::map<std::string, std::string> files;
    std::istringstream lines(text);

    for (std::string line; std::getline(lines, line);) {
        std::vector<std::string> fields;
        std::istringstream row(line);

        for (std::string field; std::getline(row, field, '\t');) {
            fields.push_back(field);
        }

        if (fields.size() != 9) {
            throw VoyemuError("SYSTEM_BASE", "invalid system base manifest row");
        }

        if (fields[0] == "FILE" && !files.emplace(fields[8], fields[7]).second) {
            throw VoyemuError("SYSTEM_BASE", "duplicate system base manifest path");
        }
    }

    return files;
}

// The APKs of a base by guest path with their SHA-256, from android_system_base_files: every
// regular file under /system/ whose name ends in .apk.
inline std::map<std::string, std::string>
android_system_base_apks(const std::map<std::string, std::string> &files) {
    std::map<std::string, std::string> apks;

    for (const auto &[path, sha256] : files) {
        if (path.starts_with("/system/") && path.size() > 12 && path.ends_with(".apk")) {
            apks.emplace(path, sha256);
        }
    }

    return apks;
}
} // namespace voyemu

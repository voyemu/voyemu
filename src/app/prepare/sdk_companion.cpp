#include "sdk_companion.hpp"
#include "check.hpp"
#include "download.hpp"
#include "ext4_image.hpp"
#include "fetch.hpp"
#include "import_scope.hpp"
#include "ordinary_path.hpp"
#include "os/platform.hpp"
#include "owner_lock.hpp"
#include "process.hpp"
#include "profile_identity.hpp"
#include "profile_originals.hpp"
#include "zip_archive.hpp"
#include <regex>
#include <set>

namespace voyemu {
namespace {
constexpr Check need{"SDK_COMPANION"};
constexpr std::uint64_t max_file = 32ULL << 20;

void ordinary(const std::filesystem::path &path) {
    ordinary_path(path, need, PathForm::CanonicalAncestors, "normalized companion path required",
                  "linked companion path rejected", PathLinks::Reparse);
}

void check_file(const std::filesystem::path &file, const Json &pin, std::uint64_t maximum) {
    ordinary(file);
    need(pin.at("bytes").is_number_unsigned() && pin.at("bytes") > 0 &&
                 pin.at("bytes") <= maximum && std::filesystem::is_regular_file(file) &&
                 std::filesystem::hard_link_count(file) == 1 &&
                 std::filesystem::file_size(file) == pin.at("bytes").get<std::uint64_t>() &&
                 sha256_text(pin.at("sha256").get<std::string>()) &&
                 sha256_file(file) == pin.at("sha256").get<std::string>(),
         "file differs from its pin: " + file.filename().string());
}

std::filesystem::path companion_cache(const std::filesystem::path &root, const Json &profile) {
    const auto &target = profile.at("target");
    const auto name = profile.at("id").get<std::string>();
    const auto key = target.value("companionKey", std::string{});

    need(valid_profile_name(name) && sha256_text(key) &&
                 key == profile_companion_key(target.at("companion"), profile.at("original")),
         "resolved companion cache key required");
    const auto cache = root / ".local/profiles" / name / sdk_companion_directory / key;
    ordinary(cache);

    return cache;
}

std::filesystem::path output_name(const Json &pin) {
    const auto output = std::filesystem::path(pin.at("file").get<std::string>());
    const auto basename = output.filename();

    need(output.parent_path() == sdk_companion_directory &&
                 std::regex_match(basename.string(), std::regex("[A-Za-z0-9_.@+-]+")) &&
                 basename != "." && basename != ".." && !pin.contains("source") &&
                 !pin.contains("acquisition") && pin.value("type", std::string("file")) == "file",
         "named companion output pin required");

    return basename;
}

struct CompanionFile {
    std::string id;
    std::filesystem::path output;
    Json pin, source, transform;
};

std::vector<CompanionFile> plan_files(const Json &companion, const Json &originals) {
    const auto &files = companion.at("files");

    need(files.is_object() && !files.empty() && files.size() <= 128,
         "bounded companion file map required");
    std::set<std::filesystem::path> outputs;
    std::map<std::pair<std::string, std::string>, bool> image_sources;
    std::vector<CompanionFile> result;

    for (const auto &[id, recipe] : files.items()) {
        need(valid_profile_name(id), "safe companion file id required");
        const auto &pin = originals.at(id);
        const auto basename = output_name(pin);
        need(outputs.insert(basename).second,
             "each companion output needs a unique file pin: " + id);
        const auto source = recipe.at("source");
        const auto transform = recipe.value("transform", Json{});
        need(source.is_object() && (transform.is_null() || transform.is_object()),
             "invalid source or transform: " + id);

        if (source.contains("image")) {
            const auto image = source.at("image").get<std::string>(),
                       path = source.at("path").get<std::string>();
            need(companion.at("images").contains(image) && path.size() <= 256 &&
                         std::regex_match(path, std::regex("(/[A-Za-z0-9_.@+-]+)+")) &&
                         std::filesystem::path(path).lexically_normal() == path &&
                         path.find("/../") == std::string::npos && !path.ends_with("/..") &&
                         !path.ends_with("/."),
                 "invalid companion image input: " + id);
            const auto plain = transform.is_null();
            const auto [used, inserted] = image_sources.emplace(std::pair{image, path}, plain);
            need(inserted || (!plain && !used->second),
                 "plain outputs require separate image inputs: " + id);
        } else {
            const auto name = source.at("original").get<std::string>();
            need(originals.contains(name) && !files.contains(name) &&
                         originals.at(name).contains("acquisition") &&
                         originals.at(name).value("type", std::string("file")) == "file" &&
                         !transform.is_null(),
                 "companion transform requires a shared pinned owner file: " + id);
        }

        result.push_back({id, basename, pin, source, transform});
    }

    return result;
}

void extract_images(const Json &companion, const std::vector<CompanionFile> &files,
                    const std::filesystem::path &archive, const std::filesystem::path &stage,
                    std::uint64_t reserve) {
    const auto &images = companion.at("images");
    const auto archive_pin = companion.at("archive").at("sha256").get<std::string>();

    need(images.is_object() && !images.empty() && images.size() <= 4,
         "bounded companion images required");

    for (const auto &[id, image] : images.items()) {
        const auto member = image.at("member").get<std::string>();
        const auto extent = image.at("bytes").get<std::uint64_t>();
        const auto partition = image.value("partition", std::string{});
        need(valid_profile_name(id) && image.at("bytes").is_number_unsigned() && extent > 0 &&
                     extent <= (8ULL << 30) &&
                     std::regex_match(member, std::regex("[A-Za-z0-9_]+/[A-Za-z0-9_]+[.]img")) &&
                     (partition.empty() || partition == "system" || partition == "vendor"),
             "invalid companion image pin: " + id);
        std::set<std::string> members;
        std::map<std::string, std::uint64_t> pinned_bytes;

        for (const auto &file : files) {
            if (file.source.value("image", std::string{}) == id) {
                const auto path = file.source.at("path").get<std::string>();
                members.insert(path);

                if (file.transform.is_null()) {
                    const auto bytes = file.pin.at("bytes").get<std::uint64_t>();
                    pinned_bytes.emplace(path, bytes);
                }
            }
        }

        need(!members.empty(), "companion image has no selected inputs: " + id);
        const auto raw = stage / (id + ".img");
        extract_pinned_zip_members(archive, archive_pin, {{member, 0, extent}}, raw, extent,
                                   reserve);
        (void)extract_pinned_ext4_files(
                raw, image.at("sha256").get<std::string>(), {members.begin(), members.end()},
                stage / id, reserve, partition, nullptr, &pinned_bytes,
                partition == "system" ? LpDeviceExtent::padded_gpt : LpDeviceExtent::equal_gpt);
        std::filesystem::remove(raw);
    }
}

struct Stage {
    std::filesystem::path path;

    ~Stage() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};
} // namespace

std::filesystem::path sdk_companion_output(const std::filesystem::path &root, const Json &profile,
                                           const std::string &id) {
    const auto &pin = profile.at("original").at(id);

    need(profile.at("target").at("companion").at("files").contains(id) &&
                 pin.at("bytes").is_number_unsigned() && pin.at("bytes") > 0 &&
                 pin.at("bytes") <= max_file,
         "bounded companion output required");
    const auto output = companion_cache(root, profile) / output_name(pin);
    ordinary(output);

    return output;
}

void prepare_sdk_companion(const std::filesystem::path &root, const Json &profile,
                           const JavaPreparationRuntime &runtime, bool offline,
                           std::uint64_t reserve) {
    const auto target = profile.value("target", Json::object());
    const auto companion = target.value("companion", Json{});

    if (companion.is_null()) {
        return;
    }

    const auto &pins = profile.at("original");
    const auto files = plan_files(companion, pins);
    const auto name = profile.at("id").get<std::string>();
    const auto output = companion_cache(root, profile);
    const auto cache = output.parent_path();
    const auto profiles = root / ".local/profiles";
    const auto external = external_profile_originals_directory(root, name, &profile);
    const auto originals = external.empty() ? profiles / name / "originals" : external;

    if (!std::filesystem::exists(originals)) {
        throw VoyemuError("FETCH_MISSING", "import the owner firmware for " + name);
    }

    ordinary(originals);
    need(std::filesystem::is_directory(originals), "owner firmware directory required");
    // A direct build already holds the local import lock. Kit readers share it, so serialize
    // their cache writes separately without upgrading or releasing the command's lock.
    std::unique_ptr<os::FileLock> lock;

    if (!cli::ImportIntermediates::active(root, name)) {
        ensure_private_directory(profiles);
        lock = owner_lock(profiles / (name + ".fetch.lock"));
        need(lock->held(), "owner inputs are being imported");
    } else if (!external.empty()) {
        lock = owner_lock(profiles / (name + ".companion.lock"));
        need(lock->held(), "companion cache is being prepared");
    }

    // Validate the relative owner input paths with the same rules as fetch.
    (void)original_input_plan(profile);
    std::map<std::string, std::filesystem::path> owner_sources;

    for (const auto &file : files) {
        if (file.source.contains("image")) {
            continue;
        }

        const auto &input = pins.at(file.source.at("original").get<std::string>());
        const auto relative = input.at("file").get<std::string>();
        const auto source = originals / relative;
        ordinary(source);

        if (!std::filesystem::exists(source)) {
            throw VoyemuError("FETCH_MISSING", "declared original input missing: " + relative);
        }

        check_file(source, input, 256ULL << 20);
        owner_sources.emplace(file.id, source);
    }

    if (std::filesystem::exists(output)) {
        need(std::filesystem::is_directory(std::filesystem::symlink_status(output)),
             "companion cache must be a directory");
        bool valid = true;

        for (const auto &file : files) {
            ordinary(output / file.output);

            try {
                check_file(output / file.output, file.pin, max_file);
            } catch (const VoyemuError &) {
                valid = false;
                break;
            }
        }

        if (valid) {
            return;
        }

        // Only the exclusive writer can replace a damaged cache from the pinned archive.
        std::filesystem::remove_all(output);
        need(os::sync_directory(output.parent_path()), "companion cache removal sync failed");
    }

    const auto &archive = companion.at("archive");
    const auto url = archive.at("url").get<std::string>();
    const auto archive_pin = archive.at("sha256").get<std::string>();
    const auto extent = archive.at("bytes").get<std::uint64_t>();
    need(archive.at("bytes").is_number_unsigned() && extent > 0 && extent <= (8ULL << 30) &&
                 sha256_text(archive_pin) &&
                 url.starts_with("https://dl.google.com/android/repository/sys-img/"),
         "pinned Android SDK companion archive required");
    const auto downloaded = download_pinned({url,
                                             archive_pin,
                                             extent,
                                             DownloadEncoding::raw,
                                             "Android SDK companion",
                                             {},
                                             {},
                                             false},
                                            root / ".local/toolchains/downloads/native", offline,
                                            reserve);
    need(downloaded.bytes == extent, "SDK companion archive extent differs");
    ordinary(cache);
    ensure_private_directory(cache);
    need(os::sync_directory(cache.parent_path()), "companion cache parent sync failed");
    const auto temporary = cache / (".stage-" + random_token());
    need(std::filesystem::create_directory(temporary), "fresh companion stage required");
    const Stage stage{temporary};
    ensure_private_directory(stage.path);
    const auto images = stage.path / "images";
    ensure_private_directory(images);
    extract_images(companion, files, downloaded.file, images, reserve);
    const auto pending = stage.path / "outputs";
    ensure_private_directory(pending);

    auto java = runtime.jdk / "bin" / ("java" + std::string(os::executable_suffix));
    need(sha256_file(java) == runtime.java_sha256, "Java runtime differs from its pin");
    const auto classpath = java_preparation_classpath(root, runtime);

    for (const auto &file : files) {
        std::filesystem::path source;

        if (file.source.contains("image")) {
            const auto path = file.source.at("path").get<std::string>();
            source = images / file.source.at("image").get<std::string>() / path.substr(1);
        } else {
            source = owner_sources.at(file.id);
        }

        const auto destination = pending / file.output;

        if (file.transform.is_null()) {
            std::filesystem::rename(source, destination);
        } else {
            ProcessSpec command;
            command.executable = java;
            command.directory = stage.path;
            command.environment = {{"JAVA_TOOL_OPTIONS", ""},
                                   {"JDK_JAVA_OPTIONS", ""},
                                   {"_JAVA_OPTIONS", ""},
                                   {"CLASSPATH", ""}};
            command.arguments = {"-Xmx256m",
                                 "-cp",
                                 classpath,
                                 "com.voyemu.prepare.DerivedInputs",
                                 source.string(),
                                 destination.string(),
                                 file.transform.dump()};
            const auto result = execute(command, 60000, 4096);
            need(!result.timed_out && result.exit_code == 0,
                 "companion transform failed for " + file.id + ": " + result.output);
        }

        check_file(destination, file.pin, max_file);
        need(os::sync_file(destination) == os::FileSync::synced,
             "companion output sync failed: " + file.id);
    }

    ordinary(output);
    need(os::sync_directory(pending), "companion stage sync failed");
    need(os::rename_exclusive(pending, output),
         "exclusive companion publication on the same filesystem required");
    need(os::sync_directory(cache) && os::sync_directory(stage.path),
         "companion publication sync failed");
}
} // namespace voyemu

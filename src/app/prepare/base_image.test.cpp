#include "base_image.hpp"
#include "archive_fixture.hpp"
#include "disk_space.hpp"
#include "download.hpp"
#include "process.hpp"
#include "profile_build.hpp"
#include "profile_catalog.hpp"
#include <fstream>
#include <iostream>
using namespace voyemu;

static void verify_deps_base(const std::filesystem::path &root, Json descriptor) {
    const std::string profile = "fixture";
    const auto source = root / "profiles" / profile / "profile.json";
    const auto downloads = root / ".local/toolchains/downloads/native";

    ensure_private_directory(source.parent_path());
    ensure_private_directory(downloads);
    const auto zip =
            stored_zip_fixture({{"image/kernel-ranchu", "boot"}, {"image/system.img", "data"}});
    const auto pin = sha256_bytes(zip);
    const auto base = root / ".local/profiles/common/android-base" / pin;
    const auto archive = downloads / (pin + ".blob");
    std::ofstream(archive, std::ios::binary) << zip;
    descriptor["sha256"] = pin;
    descriptor["clean_base"]["images"] = {{"system.img", sha256_bytes("data")}};
    descriptor["clean_base"]["boot_files"] = {{"kernel-ranchu", sha256_bytes("boot")}};
    Json receipt = {{"schema", 1},
                    {"native", true},
                    {"prepared_VM", false},
                    {"package", descriptor.at("package")},
                    {"revision", descriptor.at("revision")},
                    {"archive_sha256", pin},
                    {"bytes", 8}};
    receipt["files"]["kernel-ranchu"] = {{"bytes", 4}, {"sha256", sha256_bytes("boot")}};
    receipt["files"]["system.img"] = {{"bytes", 4}, {"sha256", sha256_bytes("data")}};
    write_private_json(root / "expected.json", receipt);
    descriptor["clean_base"]["receipt_sha256"] = sha256_file(root / "expected.json");
    write_private_json(source, {{"id", profile}, {"android", descriptor}});
    auto reject = [&](std::string_view code, std::uint64_t margin = 0) {
        try {
            prepare_portable_base(root, profile, true, margin);
        } catch (const std::exception &error) {
            if (std::string_view(error.what()).starts_with(code)) {
                return;
            }

            throw;
        }

        throw std::runtime_error("deps accepted invalid base: " + std::string(code));
    };

    constexpr std::uint64_t expanded = 8, reserve = 2ULL << 30;
    require_available_space("SDK_SPACE", root, expanded + reserve, expanded, reserve);
    try {
        require_available_space("SDK_SPACE", root, expanded + reserve - 1, expanded, reserve);
        throw std::runtime_error("one byte below extraction reserve accepted");
    } catch (const cli::LocalizedError &error) {
        if (!std::string_view(error.what()).starts_with("SDK_SPACE:")) {
            throw;
        }
    }

    reject("SDK_SPACE:", std::numeric_limits<std::uint64_t>::max());

    if (std::filesystem::exists(base)) {
        throw std::runtime_error("base created below reserve");
    }

    std::filesystem::remove(archive);
    ensure_private_directory(base);
    write_private_json(base / "base.json", receipt);
    std::ofstream(base / "kernel-ranchu") << "boot";
    std::ofstream(base / "system.img") << "data";

    if (!prepare_portable_base(root, profile, true, 0).at("boot_files_verified").get<bool>()) {
        throw std::runtime_error("offline base not verified");
    }

    if (!profile_has_android_base(root, profile) || profile_has_android_base(root, {})) {
        throw std::runtime_error("deps requires a base only for the selected profile");
    }

    for (const auto &record : embedded_profile_catalog()) {
        const auto id = record.at("id").get<std::string>();
        const auto &definition = record.at("definition");

        if (!definition.contains("targets")) {
            continue;
        }

        for (const auto &[name, target] : definition.at("targets").items()) {
            if (!profile_has_android_base(root, id, name)) {
                throw std::runtime_error("installed target skipped the Android base");
            }
        }
    }

    auto missing = descriptor;
    missing.erase("clean_base");
    Json unresolved = {{"id", profile}, {"android", missing}};

    for (const auto *status : {"", "ready", "incomplete"}) {
        if (*status) {
            unresolved["status"] = status;
        }

        write_private_json(source, unresolved);
        const bool incomplete = std::string_view(status) == "incomplete";
        try {
            if (profile_has_android_base(root, profile) || !incomplete) {
                throw std::runtime_error("wrong handling of a missing clean base");
            }
        } catch (const VoyemuError &error) {
            if (incomplete || error.code() != "BASE_DESCRIPTOR") {
                throw;
            }
        }
    }

    auto targeted =
            Json{{"id", profile},
                 {"android", descriptor},
                 {"targets", {{"arm", {{"guestAbi", "arm64-v8a"}, {"preparation", "sdk"}}}}}};
    write_private_json(source, targeted);

    if (profile_has_android_base(root, profile) ||
        !profile_has_android_base(root, profile, "arm")) {
        throw std::runtime_error("deps did not resolve the selected target");
    }

    targeted["android"]["clean_base"].erase("receipt_sha256");
    write_private_json(source, targeted);
    try {
        (void)profile_has_android_base(root, profile, "arm");
        throw std::runtime_error("invalid Android target silently skipped");
    } catch (const VoyemuError &error) {
        if (error.code() != "BASE_DESCRIPTOR") {
            throw;
        }
    }

    for (const auto *name : {"system.img", "vendor.img"}) {
        auto wrong_image = descriptor;
        wrong_image["clean_base"]["images"][name] = sha256_bytes("fake");
        write_private_json(source, {{"id", profile}, {"android", wrong_image}});
        reject("PROFILE_BUILD:");
    }

    auto missing_system = descriptor;
    missing_system["clean_base"]["images"] = {{"vendor.img", sha256_bytes("data")}};
    write_private_json(source, {{"id", profile}, {"android", missing_system}});
    reject("BASE_DESCRIPTOR:");
    auto wrong_boot = descriptor;
    wrong_boot["clean_base"]["boot_files"]["kernel-ranchu"] = sha256_bytes("fake");
    write_private_json(source, {{"id", profile}, {"android", wrong_boot}});
    reject("PROFILE_BUILD:");
    write_private_json(source, {{"id", profile}, {"android", descriptor}});
    std::ofstream(base / "extra") << "foreign";
    reject("BASE_CACHE:");
    std::filesystem::remove(base / "extra");
    std::ofstream(base / "system.img") << "fake";
    reject("BASE_CACHE:");
    receipt["files"]["system.img"]["sha256"] = sha256_bytes("fake");
    write_private_json(base / "base.json", receipt);
    reject("BASE_CACHE:");
}

static void publication(const std::filesystem::path &root) {
    const auto archive = root / "fixture.zip", cache = root / "images";

    ensure_private_directory(cache);
    std::vector<ArchiveFixtureEntry> entries = {
            {"sdk/source.properties", "AndroidVersion.ApiLevel=28\nSystemImage.Abi=arm64-v8a\n"
                                      "Pkg.Revision=1\nSystemImage.TagId=default\n"}};

    for (const auto *name :
         {"system.img", "vendor.img", "userdata.img", "encryptionkey.img", "kernel-ranchu",
          "ramdisk.img", "advancedFeatures.ini", "build.prop"}) {
        entries.push_back({std::string("sdk/") + name, name});
    }

    write_archive_fixture(archive, entries, true);
    const auto pin = sha256_file(archive);
    const auto key = cache / pin;
    Json descriptor = {{"package", "system-images;android-28;default;arm64-v8a"},
                       {"revision", "1"},
                       {"url", "https://dl.google.com/android/repository/sys-img/android/test.zip"},
                       {"sha256", pin}};
    auto &clean = descriptor["clean_base"];
    clean["boot_files"]["kernel-ranchu"] = sha256_bytes("kernel-ranchu");
    clean["images"]["system.img"] = sha256_bytes("system.img");
    clean["files"]["build.prop"] = sha256_bytes("build.prop");
    clean["receipt_sha256"] = std::string(64, '0');
    bool refused = false;
    try {
        prepare_native_base_image(descriptor, archive, key, 0);
    } catch (const VoyemuError &error) {
        refused = error.code() == "BASE_CACHE";
    }

    if (!refused || !std::filesystem::is_empty(cache)) {
        throw std::runtime_error("unregistered receipt occupied the clean base key");
    }

    Json files = Json::object();
    std::size_t total = 0;

    for (const auto &entry : entries) {
        files[entry.name.substr(4)] = {{"bytes", entry.data.size()},
                                       {"sha256", sha256_bytes(entry.data)}};
        total += entry.data.size();
    }

    const Json expected = {{"schema", 1},     {"package", descriptor.at("package")},
                           {"revision", "1"}, {"archive_sha256", pin},
                           {"files", files},  {"bytes", total},
                           {"native", true},  {"prepared_VM", false}};
    clean["receipt_sha256"] = sha256_bytes(expected.dump() + "\n");

    if (prepare_native_base_image(descriptor, archive, key, 0) != expected ||
        verify_native_base_image(descriptor, key) != expected) {
        throw std::runtime_error("clean base retry did not publish the exact inventory");
    }
}

int main(int argc, char **argv) {
    try {
        const auto qinggan09 =
                embedded_profile_names(ProfilePlatform::qinggan09, ProfileBoard::sa8155).at(0);
        const auto descriptor = embedded_profile(qinggan09).at("definition").at("android");

        if (native_base_api(descriptor) != 28) {
            throw std::runtime_error("A9 clean base API differs");
        }

        const auto api30 =
                embedded_profile("free-11-chinese-20260731-7.3.1").at("definition").at("android");

        if (argc == 3 && (std::string_view(argv[1]) == "--verify-api30-cache" ||
                          std::string_view(argv[1]) == "--verify-api28-cache")) {
            const auto result = verify_native_base_image(
                    std::string_view(argv[1]) == "--verify-api30-cache" ? api30 : descriptor,
                    std::filesystem::canonical(argv[2]));
            std::cout << Json{{"valid", true},
                              {"archive_required", false},
                              {"files", result.at("files").size()},
                              {"bytes", result.at("bytes")}}
                                 .dump()
                      << '\n';

            return 0;
        }

        if (argc == 3 && std::string_view(argv[1]) == "--fetch-api30") {
            const auto root = std::filesystem::canonical(argv[2]);
            const auto result = download_pinned({api30.at("url").get<std::string>(),
                                                 api30.at("sha256").get<std::string>(), 548363615},
                                                root / ".local/toolchains/downloads/native", false,
                                                24ULL << 30);
            std::cout << Json{{"file", result.file.string()},
                              {"bytes", result.bytes},
                              {"sha256", sha256_file(result.file)},
                              {"cached", result.cached},
                              {"native_https", true}}
                                 .dump()
                      << '\n';

            return 0;
        }

        if (argc == 4 && std::string_view(argv[1]) == "--prepare-api30") {
            std::cout << prepare_native_base_image(api30, std::filesystem::canonical(argv[2]),
                                                   std::filesystem::path(argv[3]), 24ULL << 30)
                                 .dump(2)
                      << '\n';

            return 0;
        }

        auto x86 = api30;
        x86["package"] = "system-images;android-30;default;x86_64";
        x86["url"] = "https://dl.google.com/android/repository/sys-img/android/x86_64-30_r11.zip";

        if (native_base_identity(x86).abi != "x86_64" || native_base_api(x86) != 30 ||
            native_base_identity(api30).abi != "arm64-v8a") {
            throw std::runtime_error("clean Android API/ABI mismatch");
        }

        auto mixed = x86;
        mixed["url"] = api30.at("url");
        bool mixed_rejected = false;
        try {
            (void)native_base_identity(mixed);
        } catch (const VoyemuError &error) {
            mixed_rejected = error.code() == "BASE_DESCRIPTOR";
        }

        if (!mixed_rejected) {
            throw std::runtime_error("x86_64 package accepted an archive of another ABI");
        }

        const auto accelerated = [](const Json &image, const Json &acceleration) {
            return Json{{"android", image}, {"emulator", {{"acceleration", acceleration}}}};
        };

        if (android_acceleration_required({{"android", api30}}) ||
            !android_acceleration_required(accelerated(api30, "required")) ||
            !android_acceleration_required(accelerated(x86, "required")) ||
            android_guest_abi({{"android", x86}}) != "x86_64" ||
            android_guest_abi(Json::object()) != "arm64-v8a") {
            throw std::runtime_error("guest ABI or acceleration contract differs");
        }

        bool refused = false;
        try {
            (void)android_acceleration_required(accelerated(x86, "kvm"));
        } catch (const VoyemuError &) {
            refused = true;
        }

        if (!refused) {
            throw std::runtime_error("host-specific acceleration value accepted");
        }

        // Acceleration follows the guest ABI, never a host or target name.
        if (!android_hardware_acceleration(os::host_android_abi) ||
            android_hardware_acceleration("unknown-abi")) {
            throw std::runtime_error("hardware acceleration differs from the host ABI");
        }

        if (native_base_api(api30) != 30) {
            throw std::runtime_error("registered API30 descriptor rejected");
        }

        for (const auto &package : {"system-images;android-29;default;arm64-v8a",
                                    "system-images;android-30;default;x86_64",
                                    "system-images;android-30;default;armeabi-v7a"}) {
            auto wrong = api30;
            wrong["package"] = package;
            bool rejected = false;
            try {
                native_base_api(wrong);
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error("wrong clean base API/ABI accepted");
            }
        }

        // The contents of the clean base are pinned only in the clean_base object of profile.json.
        if (api30.at("clean_base").at("images").at("system.img") !=
                    native_base_pin(api30, "images", "system.img") ||
            native_clean_base(descriptor).boot_files.size() != 4 ||
            native_clean_base(api30).boot_files.size() != 6) {
            throw std::runtime_error("clean base pins differ from profile.json");
        }

        auto unpinned = api30;
        unpinned.erase("clean_base");
        auto malformed = api30;
        malformed["clean_base"]["boot_files"]["kernel-ranchu"] = "wrong";

        for (const auto &value : {unpinned, malformed}) {
            bool rejected = false;
            try {
                native_clean_base(value);
            } catch (const std::exception &error) {
                rejected = std::string_view(error.what()).starts_with("BASE_DESCRIPTOR:");
            }

            if (!rejected || native_base_api(value) != 30) {
                throw std::runtime_error("missing or malformed clean base pins accepted");
            }
        }

        bool unknown_rejected = false;
        try {
            native_base_pin(api30, "images", "userdata.img");
        } catch (const std::exception &error) {
            unknown_rejected = std::string_view(error.what()).starts_with("BASE_DESCRIPTOR:");
        }

        if (!unknown_rejected) {
            throw std::runtime_error("clean base file without a pin accepted");
        }

        for (const auto &field : {"package", "revision", "url", "sha256"}) {
            auto wrong = api30;
            wrong[field] = "wrong";
            bool rejected = false;
            try {
                native_base_api(wrong);
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error("mixed API30 descriptor accepted");
            }
        }

        if (argc == 4 && std::string_view(argv[1]) == "--prepare") {
            std::cout << prepare_native_base_image(descriptor, std::filesystem::canonical(argv[2]),
                                                   std::filesystem::path(argv[3]))
                                 .dump(2)
                      << '\n';

            return 0;
        }

        const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                          ("voyemu-base-" + random_token());
        ensure_private_directory(root);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::filesystem::remove_all(path);
            }
        } cleanup{root};

        for (unsigned mode = 0; mode < 3; ++mode) {
            auto value = descriptor;

            if (mode == 0) {
                value["package"] = "system-images;android-29;default;arm64-v8a";
            }

            if (mode == 1) {
                value["revision"] = "latest";
            }

            if (mode == 2) {
                value["sha256"] = "missing";
            }

            bool rejected = false;
            try {
                prepare_native_base_image(value, root / "missing.zip", root / "base", 0);
            } catch (const std::exception &error) {
                rejected = std::string_view(error.what()).starts_with("BASE_DESCRIPTOR:");
            }

            if (!rejected || std::filesystem::exists(root / "base")) {
                throw std::runtime_error("unsupported or unpinned base created output");
            }
        }

        publication(root);
        const auto receipt_fixture = std::filesystem::path(__FILE__).parent_path() /
                                     "fixtures/api30-base-receipt.json";
        const auto receipt = read_private_json(receipt_fixture, 512 * 1024);

        for (unsigned mode = 0; mode < 4; ++mode) {
            const auto cache = root / ("cached-" + std::to_string(mode));
            ensure_private_directory(cache);

            if (mode) {
                std::filesystem::copy_file(receipt_fixture, cache / "base.json");

                if (mode == 2) {
                    const auto first = receipt.at("files").begin();
                    const auto file = cache / first.key();
                    ensure_private_directory(file.parent_path());
                    std::ofstream bad(file, std::ios::binary);
                    const std::string bytes(first.value().at("bytes").get<std::size_t>(), '\0');
                    bad.write(bytes.data(), bytes.size());
                }

                if (mode == 3) {
                    auto forged = receipt;
                    forged["files"]["system.img"]["sha256"] = std::string(64, '0');
                    write_private_json(cache / "base.json", forged);
                }
            }

            bool rejected = false;
            try {
                verify_native_base_image(api30, cache);
            } catch (const std::exception &e) {
                rejected = std::string_view(e.what()).starts_with("BASE_CACHE:");
            }

            if (!rejected) {
                throw std::runtime_error("missing, corrupt or forged extracted base accepted");
            }

            if (std::filesystem::exists(cache / "archive.zip")) {
                throw std::runtime_error("cache validation invented an archive");
            }
        }

        // A cache extracted from another archive or with another receipt than profile.json pins.
        auto wrong_cache_pin = api30;
        wrong_cache_pin["sha256"] = std::string(64, '0');
        auto wrong_receipt_pin = api30;
        wrong_receipt_pin["clean_base"]["receipt_sha256"] = std::string(64, '0');

        for (const auto &[value, reason] :
             {std::pair{wrong_cache_pin, "BASE_CACHE: registered extraction identity differs"},
              std::pair{wrong_receipt_pin, "BASE_CACHE: registered extraction receipt differs"}}) {
            std::string error;
            try {
                verify_native_base_image(value, root / "cached-1");
            } catch (const std::exception &e) {
                error = e.what();
            }

            if (error != reason) {
                throw std::runtime_error("unregistered cached base identity accepted");
            }
        }

        verify_deps_base(root, descriptor);
        std::cout << "native clean base descriptor guards passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

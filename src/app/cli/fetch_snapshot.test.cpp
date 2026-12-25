#include "fetch_snapshot.hpp"
#include "error.hpp"
#include "ext4_fixture.hpp"
#include "fetch.hpp"
#include "import_scope.hpp"
#include "process.hpp"
#include "startup_animation_fixture.hpp"
#include <fstream>
#include <iostream>
using namespace voyemu;

static void check(bool value, const char *why) {
    if (!value) {
        throw std::runtime_error(why);
    }
}

// A synthetic partition snapshot without QNX images imports the Android originals of a profile
// without profile-qnx.json through the owner update route of acquisition.format.
int main(int argc, char **argv) try {
    check(argc == 2 || (argc == 3 && std::string_view(argv[2]) == "--unpacked"),
          "project root and optional --unpacked required");
    const auto project = std::filesystem::canonical(argv[1]);
    ensure_private_directory(project / ".local/build/tmp");
    const auto root = project / ".local/build/tmp" / ("snapshot-update-" + random_token());
    check(std::filesystem::create_directory(root), "fresh fixture root");
    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{root};
    const std::string profile = "test-snapshot", package = "synthetic package",
                      vendor_file = "<vendor/>";
    const auto system = ext4_fixture::build({{"/system/priv-app/One/One.apk", package}}),
               vendor = ext4_fixture::build({{"/etc/one.xml", vendor_file}}),
               vbmeta = std::string(4096, 'v');
    const auto snapshot = root / "snapshot.zip";
    startup_fixture::zip(snapshot,
                         {{"system.img", system}, {"vendor.img", vendor}, {"vbmeta.img", vbmeta}});
    auto image = [](const std::string &name, const std::string &bytes) {
        return Json{
                {"file", name + ".img"}, {"bytes", bytes.size()}, {"sha256", sha256_bytes(bytes)}};
    };
    const Json original = {
            {"One",
             {{"file", "One.apk"},
              {"bytes", package.size()},
              {"sha256", sha256_bytes(package)},
              {"source", {{"package", "com.example.one"}}},
              {"acquisition", {{"image", "system"}, {"path", "/system/priv-app/One/One.apk"}}}}},
            {"VendorOne",
             {{"file", "vendor/one.xml"},
              {"bytes", vendor_file.size()},
              {"sha256", sha256_bytes(vendor_file)},
              {"source", {{"path", "/vendor/etc/one.xml"}}},
              {"acquisition", {{"image", "vendor"}, {"path", "/vendor/etc/one.xml"}}}}}};
    const auto directory = root / "profiles" / profile;
    ensure_private_directory(directory);
    const Json definition = {{"schema", 1},
                             {"original", original},
                             {"acquisition",
                              {{"format", "pinned-snapshot-raw-images"},
                               {"diff", false},
                               {"archive",
                                {{"file", "snapshot.zip"},
                                 {"bytes", std::filesystem::file_size(snapshot)},
                                 {"sha256", sha256_file(snapshot)}}},
                               {"images",
                                {{"system", image("system", system)},
                                 {"vendor", image("vendor", vendor)},
                                 {"vbmeta", image("vbmeta", vbmeta)}}}}}};
    write_private_json(directory / "profile.json", definition);
    const auto originals = root / ".local/profiles" / profile / "originals";
    const auto pin = originals / "One.apk", nested = originals / "vendor/one.xml";

    try {
        const cli::ImportIntermediates owner(root, profile);
        import_owner_profile_inputs(root, profile, snapshot, 0);
        check(std::filesystem::exists(pin) && std::filesystem::exists(nested), "missing import");
        throw VoyemuError("FIXTURE", "failure after import");
    } catch (const VoyemuError &error) {
        check(error.code() == "FIXTURE", "owner could not import under its own lock");
    }

    check(!std::filesystem::exists(pin) && !std::filesystem::exists(nested),
          "exception left imported pins");
    {
        const cli::ImportIntermediates owner(root, profile);
        import_owner_profile_inputs(root, profile, snapshot, 0);
        std::filesystem::rename(pin, root / "old.apk");
        std::ofstream(pin) << package;
    }
    check(sha256_file(pin) == sha256_bytes(package) && !std::filesystem::exists(nested),
          "same-byte replacement lost or nested import retained");
    const auto imported = import_owner_profile_inputs(root, profile, snapshot, 0);
    check(imported.at("source") == "partition-snapshot" && imported.at("cached") == false &&
                  !imported.contains("qnx"),
          "snapshot import result differs");
    check(sha256_file(originals / "One.apk") == sha256_bytes(package) &&
                  sha256_file(originals / "vendor/one.xml") == sha256_bytes(vendor_file),
          "snapshot originals differ");
    check(!std::filesystem::exists(root / ".local/profiles" / profile / "qnx"),
          "snapshot import created QNX inputs");
    check(import_owner_profile_inputs(root, profile, snapshot, 0).at("cached") == true,
          "verified snapshot originals were not reused");

    const auto incorrect = root / "same-size-wrong.zip";
    std::filesystem::copy_file(snapshot, incorrect);
    std::fstream(incorrect, std::ios::in | std::ios::out | std::ios::binary).put('X');
    bool bad_pin = false;

    try {
        import_owner_profile_inputs(root, profile, incorrect, 0);
    } catch (const VoyemuError &error) {
        bad_pin = error.code() == "ZIP_PIN";
    }

    check(bad_pin && sha256_file(originals / "One.apk") == sha256_bytes(package),
          "retained originals must not bypass the supplied ZIP pin");

    if (argc == 3) {
        const auto unpacked = root / "unpacked update";
        const auto make_member = [&](const char *name, std::string_view bytes) {
            std::ofstream file(unpacked / name, std::ios::binary | std::ios::trunc);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            check(bool(file), "write unpacked fixture member");
        };
        const std::string extracted_profile = "test-unpacked";
        const auto recipe = root / "profiles" / extracted_profile;
        ensure_private_directory(recipe);
        write_private_json(recipe / "profile.json", definition);
        ensure_private_directory(unpacked);
        make_member("system.img", system);
        make_member("vendor.img", vendor);
        make_member("vbmeta.img", vbmeta);
        make_member("unrelated.apk", "ignore unrelated files");
        const auto unpacked_originals = root / ".local/profiles" / extracted_profile / "originals";
        const auto reject = [&](const std::filesystem::path &source, const char *reason) {
            bool rejected = false;

            try {
                import_owner_profile_inputs(root, extracted_profile, source, 0);
            } catch (const VoyemuError &) {
                rejected = true;
            }

            check(rejected, reason);
            check(!std::filesystem::exists(unpacked_originals / "One.apk") &&
                          !std::filesystem::exists(unpacked_originals / "vendor/one.xml"),
                  "invalid unpacked source published a partial input set");
        };

        make_member("vendor.img", std::string(vendor.size(), 'x'));
        reject(unpacked, "unpacked import accepted a same-size wrong member");
        make_member("vendor.img", vendor);
        std::filesystem::remove(unpacked / "vbmeta.img");
        reject(unpacked, "unpacked import accepted a missing pinned member");
        make_member("vbmeta.img", vbmeta);
        std::filesystem::rename(unpacked / "vendor.img", root / "elsewhere.img");
        std::error_code link_error;
        std::filesystem::create_symlink(root / "elsewhere.img", unpacked / "vendor.img",
                                        link_error);

        if (!link_error) {
            reject(unpacked, "unpacked import followed a symlink to a valid image");
            std::filesystem::remove(unpacked / "vendor.img");
        }

        std::filesystem::rename(root / "elsewhere.img", unpacked / "vendor.img");
        const auto extracted = import_owner_profile_inputs(root, extracted_profile, unpacked, 0);
        check(extracted.at("cached") == false &&
                      sha256_file(unpacked_originals / "One.apk") ==
                              sha256_file(originals / "One.apk") &&
                      sha256_file(unpacked_originals / "vendor/one.xml") ==
                              sha256_file(originals / "vendor/one.xml"),
              "unpacked originals differ from the pinned ZIP import");
        check(import_owner_profile_inputs(root, extracted_profile, unpacked, 0).at("cached") ==
                      true,
              "verified unpacked originals were not reused");
    }

    std::cout << "Snapshot owner import without QNX PASS: system and vendor originals\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

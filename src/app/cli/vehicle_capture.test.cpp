#include "vehicle_capture.hpp"
#include "process.hpp"
#include "qnx_originals_directory.hpp"
#include "qnx_qinggan11.hpp"
#include <fstream>
#include <iostream>
#include <tuple>
#include <vector>
using namespace voyemu;
namespace {
void word(std::string &bytes, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes += static_cast<char>(value >> (i * 8));
    }
}

std::uint32_t crc(std::string_view bytes) {
    std::uint32_t value = ~0U;

    for (unsigned char byte : bytes) {
        value ^= byte;

        for (unsigned i = 0; i < 8; ++i) {
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320 : 0);
        }
    }

    return ~value;
}

void zip(const std::filesystem::path &file, const Json &originals) {
    std::string local, central;

    for (auto it = originals.begin(); it != originals.end(); ++it) {
        const auto name = "qnx/" + it.key(), bytes = "owner-" + it.key();
        const auto at = local.size();
        word(local, 0x04034b50, 4);
        word(local, 20, 2);
        word(local, 0, 2);
        word(local, 0, 2);
        word(local, 0, 4);
        word(local, crc(bytes), 4);
        word(local, bytes.size(), 4);
        word(local, bytes.size(), 4);
        word(local, name.size(), 2);
        word(local, 0, 2);
        local += name;
        local += bytes;
        word(central, 0x02014b50, 4);
        word(central, 20, 2);
        word(central, 20, 2);
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 4);
        word(central, crc(bytes), 4);
        word(central, bytes.size(), 4);
        word(central, bytes.size(), 4);
        word(central, name.size(), 2);
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 2);
        word(central, 0, 4);
        word(central, at, 4);
        central += name;
    }

    const auto offset = local.size();
    local += central;
    word(local, 0x06054b50, 4);
    word(local, 0, 2);
    word(local, 0, 2);
    word(local, originals.size(), 2);
    word(local, originals.size(), 2);
    word(local, central.size(), 4);
    word(local, offset, 4);
    word(local, 0, 2);
    std::ofstream output(file, std::ios::binary);
    output.write(local.data(), local.size());

    if (!output) {
        throw std::runtime_error("fixture ZIP write");
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--capture-helper-fixture") {
            const auto stage = std::filesystem::path(argv[2]);
            write_private_json(stage / "result.json", {{"schema", 1},
                                                       {"profile", "fixture"},
                                                       {"vehicle_modified", false},
                                                       {"runtime_accepted", false}});
            std::cout << "capture fixture ran\n";

            return 0;
        }

        if (argc == 4 && std::string_view(argv[1]) == "--cache") {
            std::cout << materialize_qnx_originals(std::filesystem::canonical(argv[2]), argv[3],
                                                   true)
                                 .dump()
                      << '\n';

            return 0;
        }

        bool reserve_bound = false;
        try {
            materialize_qnx_originals({}, "fixture", true, (20ULL << 30) + 1);
        } catch (const std::exception &error) {
            reserve_bound = std::string(error.what()).starts_with("QNX_ORIGINALS_RESERVE_BOUND:");
        }

        if (!reserve_bound) {
            throw std::runtime_error("materialization reserve bound accepted");
        }

        bool failed = false;
        try {
            capture_vehicle_inputs("relative", "fixture", "physical");
        } catch (...) {
            failed = true;
        }

        if (!failed) {
            throw std::runtime_error("relative capture allowed");
        }

        // The read-only survey refuses the same unsafe arguments before any device or tool contact.
        for (const auto &[bad_root, serial, offline] :
             std::vector<std::tuple<std::string, std::string, bool>>{
                     {"relative", "physical", false},
                     {".", "emulator-5554", false},
                     {".", "physical", true}}) {
            bool rejected = false;
            try {
                survey_vehicle_inputs(bad_root, "fixture", serial, offline);
            } catch (...) {
                rejected = true;
            }

            if (!rejected) {
                throw std::runtime_error("survey accepted an unsafe argument");
            }
        }

        const auto root = std::filesystem::path(__FILE__)
                                  .parent_path()
                                  .parent_path()
                                  .parent_path()
                                  .parent_path() /
                          ".local/build/tmp" / ("vehicle-capture-guards-" + random_token());
        ensure_private_directory(root);
        struct Cleanup {
            std::filesystem::path p;

            ~Cleanup() {
                std::error_code e;
                std::filesystem::remove_all(p, e);
            }
        } cleanup{root};

        const auto helper_stage = root / "capture-helper";
        ensure_private_directory(helper_stage);
        ProcessSpec helper;
        helper.executable = std::filesystem::canonical(argv[0]);
        helper.directory = root;
        helper.arguments = {"--capture-helper-fixture", helper_stage.string()};
        detail::run_vehicle_capture_helper(helper, helper_stage);
        const auto response = read_private_json(helper_stage / "result.json");
        std::ifstream helper_log(helper_stage / "helper.log");
        std::string line;
        std::getline(helper_log, line);

        if (response.at("profile") != "fixture" || response.at("vehicle_modified") != false ||
            response.at("runtime_accepted") != false || line != "capture fixture ran") {
            throw std::runtime_error("vehicle capture helper did not produce its response and log");
        }

        const auto old_id = "test-qinggan11";
        const auto old_dir = root / "profiles" / old_id;
        ensure_private_directory(old_dir);
        Json foreign_originals = Json::object();

        for (const auto *name :
             {"hyp_la.img", "ifs2_la.img", "system_la.img", "ifs2_recovery_la.img"}) {
            foreign_originals[name] = {
                    {"file", name}, {"bytes", 1}, {"sha256", std::string(64, '0')}};
        }

        write_private_json(old_dir / "profile-qnx.json",
                           {{"schema", 1},
                            {"hardware_adapter", "free-11-chinese-20260731-7.3.1"},
                            {"originals", foreign_originals}});
        bool old_denied = false;
        try {
            materialize_qnx_originals(root, old_id, true);
        } catch (const std::exception &e) {
            old_denied = std::string(e.what()).starts_with("QNX_ORIGINALS_PROFILE:");
        }

        if (!old_denied) {
            throw std::runtime_error("qinggan11 adapter accepted foreign four-role descriptor");
        }

        // The pinned originals of the declared adapter pass the guard under any profile id and
        // then need their files.
        Json adapter_originals = Json::object();

        for (const auto &pin : qnx_qinggan11_adapter_originals(
                     qnx_adapter("free-11-chinese-20250710-6.11.1").adapter)) {
            adapter_originals[pin.file] = {
                    {"file", pin.file}, {"bytes", pin.bytes}, {"sha256", pin.sha256}};
        }

        for (const auto &[adapter, expected] :
             {std::pair{"free-11-chinese-20250710-6.11.1", "QNX_ORIGINALS_MISSING:"},
              std::pair{"free-11-chinese-20260731-7.3.1", "QNX_ORIGINALS_PROFILE:"}}) {
            write_private_json(old_dir / "profile-qnx.json", {{"schema", 1},
                                                              {"hardware_adapter", adapter},
                                                              {"originals", adapter_originals}});
            std::string error;
            try {
                materialize_qnx_originals(root, old_id, true);
            } catch (const std::exception &e) {
                error = e.what();
            }

            if (!error.starts_with(expected)) {
                throw std::runtime_error("adapter originals guard differs: " + error);
            }
        }

        for (const auto &serial : {"", "emulator-5554", "device;reboot"}) {
            failed = false;
            try {
                capture_vehicle_inputs(root, "fixture", serial);
            } catch (...) {
                failed = true;
            }

            if (!failed) {
                throw std::runtime_error("implicit/emulated/invalid serial allowed");
            }
        }

        const auto profile = root / "profiles/fixture";
        ensure_private_directory(profile);
        Json originals = Json::object();

        for (const auto *name :
             {"hyp_la.img", "ifs2_la.img", "system_la.img", "ifs2_recovery_la.img"}) {
            originals[name] = {{"file", name}, {"sha256", std::string(64, '0')}};
        }

        write_private_json(profile / "profile-qnx.json", {{"schema", 1}, {"originals", originals}});
        failed = false;
        try {
            materialize_qnx_originals(root, "fixture", true);
        } catch (const std::exception &error) {
            // The error names the profile and the fetch that imports its update archive.
            failed = std::string(error.what()) ==
                     "QNX_ORIGINALS_MISSING: fixture originals are not imported yet.\nGive the "
                     "update archive: voyemu fetch fixture --source=PATH/update.zip";
        }

        if (!failed) {
            throw std::runtime_error("missing owner originals/update did not fail before tools");
        }

        if (std::filesystem::exists(root / ".local")) {
            throw std::runtime_error("capture guards installed tools or contacted a device");
        }

        const std::string passion_id = "test-passion";
        const Json passion = Json::parse(
                R"PASSION({"schema":1,"status":"incomplete","hardware_adapter":"passion-11-russian-20260403-2.1.4.80","update":{"source":"owner-update","container":"zip-stored-tgz","sha256":"a1b651223453ed23d1835a70a5cac64c43247a21165ccd88d56a21cc3215ddb9","nested_member":"h53y-cdc-8155-H53_8155_OTA_1.4.0_release-soc_ota-user-secure-2.1.4.80-20260403174306.tgz","nested_sha256":"00d41ae4ff1283040e97276d3b287daf381b2ee9843a7b0f3977ec5b7a06eae4"},"originals":{"mifs_hyp_la.img":{"file":"mifs_hyp_la.img","bytes":2254664,"sha256":"1e7c487aae4f4353621f8d0301b352cc974e9037d114ff3ec2556d048512ad28","acquisition":{"kind":"raw-tar-member","member":"otaPack/mifs_hyp_la.img"}},"mifs_recovery_hyp_la.img":{"file":"mifs_recovery_hyp_la.img","bytes":2330096,"sha256":"8376e6340f719d8a4b6e572fee7a675dd7bd6e88e14c589ba2eba27ee60c239b","acquisition":{"kind":"raw-tar-member","member":"otaPack/mifs_recovery_hyp_la.img"}},"ifs2_la.img":{"file":"ifs2_la.img","bytes":200925932,"sha256":"1e942ab83e59ab78ff0096f474d3677ba7e83f6a00f86a1ebe9f0ae755a3e157","acquisition":{"kind":"raw-tar-member","member":"otaPack/ifs2_la.img"}},"ifs2_recovery_la.img":{"file":"ifs2_recovery_la.img","bytes":32080412,"sha256":"1635c921b73544411a08028005b906e677d029c047d2a6e0a041598c9847709c","acquisition":{"kind":"raw-tar-member","member":"otaPack/ifs2_recovery_la.img"}},"system_la.img":{"file":"system_la.img","bytes":2684354560,"sha256":"9e6395255f9bc51d926fd5ab604612d779de93da59ba71832ee580c8534f42ec","acquisition":{"kind":"raw-tar-member","member":"otaPack/system_la.img"}}}})PASSION");
        const auto passion_directory = root / "profiles" / passion_id;
        ensure_private_directory(passion_directory);
        write_private_json(passion_directory / "profile-qnx.json", passion);
        bool passion_missing = false;
        std::string passion_error;
        try {
            materialize_qnx_originals(root, passion_id, true);
        } catch (const std::exception &error) {
            passion_error = error.what();
            passion_missing = passion_error.starts_with("QNX_ORIGINALS_MISSING:");
        }

        if (!passion_missing) {
            throw std::runtime_error("Passion definition must fail explicitly before tools: " +
                                     passion_error);
        }

        // The descriptor is read from the profile: other bytes and pins of a non-host role are
        // the profile's own data and reach the cache check.
        auto edited = passion;
        edited["originals"]["system_la.img"]["bytes"] = 4096;
        edited["originals"]["system_la.img"]["sha256"] = std::string(64, 'b');
        edited["update"]["sha256"] = std::string(64, 'c');
        write_private_json(passion_directory / "profile-qnx.json", edited);
        passion_missing = false;
        try {
            materialize_qnx_originals(root, passion_id, true);
        } catch (const std::exception &error) {
            passion_error = error.what();
            passion_missing = passion_error.starts_with("QNX_ORIGINALS_MISSING:");
        }

        if (!passion_missing) {
            throw std::runtime_error("Passion descriptor was compared with a copy in code: " +
                                     passion_error);
        }

        for (unsigned variant = 0; variant < 6; ++variant) {
            auto bad = passion;

            if (variant == 0) {
                bad["status"] = "ready";
            }

            if (variant == 1) {
                bad["hardware_adapter"] = "free-11-chinese-20260731-7.3.1";
            }

            if (variant == 2) {
                bad["originals"].erase(bad["originals"].begin().key());
            }

            if (variant == 3) {
                bad["originals"]["mifs_hyp_la.img"]["sha256"] = std::string(64, '0');
            }

            if (variant == 4) {
                bad["update"]["sha256"] = "update";
            }

            if (variant == 5) {
                bad["originals"]["ifs2_la.img"]["file"] = "system_la.img";
            }

            write_private_json(passion_directory / "profile-qnx.json", bad);
            bool denied = false;
            try {
                materialize_qnx_originals(root, passion_id, true);
            } catch (const std::exception &error) {
                denied = std::string(error.what()).starts_with("QNX_ORIGINALS_PROFILE:");
            }

            if (!denied) {
                throw std::runtime_error("Passion descriptor mismatch escaped exact guard");
            }
        }

        write_private_json(passion_directory / "profile-qnx.json", passion);
        const auto wrong_cache = root / ".local/profiles" / passion_id / "qnx" /
                                 passion.at("originals").begin().key();
        ensure_private_directory(wrong_cache.parent_path());
        {
            std::ofstream out(wrong_cache);
            out << "wrong original";
        }
        const auto wrong_pin = sha256_file(wrong_cache);
        bool preserved = false;
        try {
            materialize_qnx_originals(root, passion_id, true);
        } catch (const std::exception &error) {
            preserved = std::string(error.what()).starts_with("QNX_ORIGINALS_CACHED_SHA:");
        }

        if (!preserved || sha256_file(wrong_cache) != wrong_pin ||
            std::filesystem::exists(root / ".local/toolchains")) {
            throw std::runtime_error(
                    "Passion cached-only failure changed inputs or installed tools");
        }

        std::filesystem::remove(wrong_cache);
        // The profile declares its own originals: a profile that locates the OSM plans of its
        // TrustZone image names six roles, and the descriptor guard follows the declaration.
        Json six = passion;
        six["originals"]["tz.mbn"] = {
                {"file", "tz.mbn"},
                {"bytes", 3186238},
                {"sha256", "6dcc467f7a9a35a173e4cc7c39c98d9b29c52646a8e41c0e9f3f4579c787839e"},
                {"acquisition", {{"kind", "raw-tar-member"}, {"member", "otaPack/tz.mbn"}}}};
        six["trustzone_osm"] = {{"original", "tz.mbn"},
                                {"level_table", 472786640},
                                {"corner_table", 472792560},
                                {"chip", 1}};
        write_private_json(passion_directory / "profile-qnx.json", six);
        passion_missing = false;
        try {
            materialize_qnx_originals(root, passion_id, true);
        } catch (const std::exception &error) {
            passion_error = error.what();
            passion_missing = passion_error.starts_with("QNX_ORIGINALS_MISSING:");
        }

        if (!passion_missing) {
            throw std::runtime_error("Six-role Passion descriptor rejected by the role guard: " +
                                     passion_error);
        }

        // A role the profile does not declare, a plan without its original and a plan that names
        // another original are still rejected.
        for (unsigned variant = 0; variant < 3; ++variant) {
            auto bad = six;

            if (variant == 0) {
                bad.erase("trustzone_osm");
            }

            if (variant == 1) {
                bad["originals"].erase("tz.mbn");
            }

            if (variant == 2) {
                bad["trustzone_osm"]["original"] = "other.mbn";
            }

            write_private_json(passion_directory / "profile-qnx.json", bad);
            bool denied = false;
            try {
                materialize_qnx_originals(root, passion_id, true);
            } catch (const std::exception &error) {
                denied = std::string(error.what()).starts_with("QNX_ORIGINALS_PROFILE:");
            }

            if (!denied) {
                throw std::runtime_error("Passion descriptor differs from its declared originals");
            }
        }

        write_private_json(passion_directory / "profile-qnx.json", passion);

        const auto inputs = root / ".local/profiles/fixture", qnx = inputs / "qnx";
        ensure_private_directory(qnx);

        for (auto it = originals.begin(); it != originals.end(); ++it) {
            const auto file = qnx / it.key();
            std::ofstream out(file, std::ios::binary);
            out << "owner-" << it.key();
            out.close();
            it.value()["sha256"] = sha256_file(file);
            it.value()["bytes"] = std::uint64_t(std::filesystem::file_size(file));
        }

        write_private_json(profile / "profile-qnx.json",
                           {{"schema", 1},
                            {"originals", originals},
                            {"update", {{"sha256", std::string(64, '0')}}}});
        const auto retained = qnx / "hyp_la.img";
        const auto before = std::filesystem::last_write_time(retained);
        const auto retained_pin = sha256_file(retained);
        const auto cached = materialize_qnx_originals(root, "fixture", true);

        if (cached.at("cached") != true || cached.at("originals_materialized") != 0 ||
            std::filesystem::last_write_time(retained) != before) {
            throw std::runtime_error("verified cache was not reused without archive/tools");
        }

        const auto clone = root / "profiles/local-copy";
        ensure_private_directory(clone);
        write_private_json(
                clone / "profile.json",
                {{"id", "local-copy"},
                 {"capture", {{"profile", "local-copy"}, {"referenceProfile", "fixture"}}}});
        write_private_json(clone / "profile-qnx.json",
                           read_private_json(profile / "profile-qnx.json"));

        if (qnx_originals_directory(root, "local-copy") != qnx ||
            materialize_qnx_originals(root, "local-copy", true).at("cached") != true ||
            std::filesystem::exists(root / ".local/profiles/local-copy")) {
            throw std::runtime_error(
                    "local copy must read reference originals without duplication");
        }

        auto bad_reference = read_private_json(clone / "profile-qnx.json");
        bad_reference["originals"]["hyp_la.img"]["sha256"] = std::string(64, "1"[0]);
        write_private_json(clone / "profile-qnx.json", bad_reference);
        bool mismatch = false;
        try {
            qnx_originals_directory(root, "local-copy");
        } catch (const std::exception &e) {
            mismatch = std::string(e.what()).starts_with("QNX_ORIGINALS_REFERENCE:");
        }

        if (!mismatch) {
            throw std::runtime_error("different reference pins accepted");
        }

        write_private_json(clone / "profile-qnx.json",
                           read_private_json(profile / "profile-qnx.json"));
        ensure_private_directory(root / ".local/profiles/local-copy/qnx");

        if (qnx_originals_directory(root, "local-copy") !=
            root / ".local/profiles/local-copy/qnx") {
            throw std::runtime_error("explicit private inputs ignored");
        }

        std::filesystem::remove(root / ".local/profiles/local-copy/qnx");
        std::filesystem::remove(root / ".local/profiles/local-copy");
        {
            std::ofstream out(retained, std::ios::binary);
            out << "different owner bytes";
        }
        const auto changed = sha256_file(retained);
        failed = false;
        try {
            materialize_qnx_originals(root, "fixture", true);
        } catch (const std::exception &error) {
            failed = std::string(error.what()).starts_with("QNX_ORIGINALS_CACHED_SHA:");
        }

        if (!failed || sha256_file(retained) != changed) {
            throw std::runtime_error("invalid cached original replaced/accepted");
        }

        {
            std::ofstream out(retained, std::ios::binary);
            out << "owner-hyp_la.img";
        }

        if (sha256_file(retained) != retained_pin) {
            throw std::runtime_error("cache fixture restoration differs");
        }

        std::filesystem::remove(qnx / "system_la.img");
        {
            std::ofstream out(inputs / "update.zip", std::ios::binary);
            out << "wrong archive";
        }
        failed = false;
        try {
            materialize_qnx_originals(root, "fixture", true);
        } catch (const std::exception &error) {
            failed = std::string(error.what()).starts_with("QNX_ORIGINALS_UPDATE_SHA:");
        }

        if (!failed || std::filesystem::exists(qnx / "system_la.img") ||
            sha256_file(retained) != retained_pin) {
            throw std::runtime_error("native bad archive touched cache or bypassed exact pin");
        }

        if (std::filesystem::exists(root / ".local/toolchains")) {
            throw std::runtime_error("native cache guards installed Java/SDK");
        }

        const auto toolchain = root / "src/app";
        ensure_private_directory(toolchain);
        const auto fixture_codec = root / "ready-codec.bin";
        {
            std::ofstream out(fixture_codec, std::ios::binary);
            out << "unused codec for raw-only import";
        }
        const Json codec = {{"file", "ready-codec.bin"}, {"sha256", sha256_file(fixture_codec)}};
        write_private_json(
                toolchain / "toolchain.json",
                {{"qnxUpdateCodec", {{"darwin", codec}, {"linux", codec}, {"win32", codec}}}});

        for (auto it = originals.begin(); it != originals.end(); ++it) {
            it.value()["update"] = {{"kind", "raw"}, {"entries", Json::array({"qnx/" + it.key()})}};
        }

        zip(inputs / "update.zip", originals);
        write_private_json(profile / "profile-qnx.json",
                           {{"schema", 1},
                            {"originals", originals},
                            {"update", {{"sha256", sha256_file(inputs / "update.zip")}}}});
        const auto retained_time = std::filesystem::last_write_time(retained);
        const auto imported = materialize_qnx_originals(root, "fixture", true, 0);

        if (imported.at("native") != true || imported.at("originals_materialized") != 1 ||
            std::filesystem::last_write_time(retained) != retained_time ||
            sha256_file(retained) != retained_pin ||
            sha256_file(qnx / "system_la.img") !=
                    originals.at("system_la.img").at("sha256").get<std::string>()) {
            throw std::runtime_error(
                    "native partial import changed cached inputs or did not promote missing image");
        }

        if (std::filesystem::exists(root / ".local/toolchains")) {
            throw std::runtime_error("native raw import installed Java/SDK");
        }

        // A ready profile captures its cluster from a vehicle while it declares none; the draft
        // that the capture writes keeps it without a cluster until an adapter is contributed.
        const auto selection = root / "profiles/selection";
        ensure_private_directory(selection);
        const auto expect = [](bool value, const char *reason) {
            if (!value) {
                throw std::runtime_error(reason);
            }
        };
        const Json android = Json::array({{{"name", "App"},
                                           {"file", "app.apk"},
                                           {"source", {{"package", "com.fixture.app"}}}}});
        write_private_json(selection / "profile.json", {{"schema", 1}, {"status", "ready"}});
        expect(!vehicle_capture_selected(selection), "profile without capture.json captured");
        write_private_json(selection / "capture.json",
                           {{"schema", 1}, {"profile", "selection"}, {"android", android}});
        expect(!vehicle_capture_selected(selection),
               "ready profile without a declared cluster capture captured");
        expect(!profile_declares_survey(selection), "profile without a survey declared one");
        // A ready profile that declares only a read-only survey keeps its ordinary pinned-originals
        // import; a survey must never route it into the draft-capture path that rewrites its
        // profile.json.
        write_private_json(selection / "capture.json",
                           {{"schema", 1},
                            {"profile", "selection"},
                            {"android", android},
                            {"survey", {{"commands", Json::array({"properties"})}}}});
        expect(profile_declares_survey(selection) && !vehicle_capture_selected(selection),
               "ready profile with a survey routed into the draft-capture path");
        write_private_json(selection / "capture.json",
                           {{"schema", 1},
                            {"profile", "selection"},
                            {"android", android},
                            {"qnx",
                             {{"host", "172.16.100.22"},
                              {"port", 8000},
                              {"images", Json::array({{{"file", "hyp_la.img"},
                                                       {"vehiclePath", "/dev/disk/hyp_a"}}})}}}});
        expect(!profile_declares_cluster(selection) && vehicle_capture_selected(selection),
               "ready profile without a cluster skipped its declared cluster capture");
        write_private_json(
                selection / "profile-qnx.json",
                {{"schema", 1},
                 {"status", "incomplete"},
                 {"originals",
                  {{"hyp_la.img", {{"file", "hyp_la.img"}, {"sha256", std::string(64, 'a')}}}}}});
        expect(!profile_declares_cluster(selection) && vehicle_capture_selected(selection),
               "capture draft declared a cluster");
        write_private_json(selection / "profile-qnx.json",
                           {{"schema", 1},
                            {"status", "incomplete"},
                            {"update", {{"sha256", std::string(64, 'b')}}}});
        expect(profile_declares_cluster(selection) && !vehicle_capture_selected(selection),
               "cluster from an owner update treated as a capture draft");
        write_private_json(selection / "profile-qnx.json",
                           {{"schema", 1},
                            {"status", "incomplete"},
                            {"hardware_adapter", "free-11-chinese-20260731-7.3.1"}});
        expect(profile_declares_cluster(selection) && !vehicle_capture_selected(selection),
               "ready profile with an experimental cluster captured again");
        write_private_json(selection / "profile-qnx.json", Json::object());
        expect(profile_declares_cluster(selection),
               "profile-qnx.json that is not an incomplete draft escaped the cluster checks");
        write_private_json(selection / "profile.json", {{"schema", 1}, {"status", "incomplete"}});
        expect(vehicle_capture_selected(selection), "incomplete profile skipped capture");
        std::filesystem::remove(selection / "profile-qnx.json");
        std::filesystem::create_directory(selection / "profile-qnx.json");
        expect(profile_declares_cluster(selection),
               "irregular profile-qnx.json escaped the cluster checks");

        std::cout
                << "owner capture, verified cache and native partial update import passed; no Java/device/tool run\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

#include "import_scope.hpp"
#include "core/process.hpp"
#include "error.hpp"
#include "os/fs.hpp"
#include "os/process.hpp"
#include "profile_originals.hpp"
#include "source_selection.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace voyemu;

namespace {
const std::string &profile() {
    static const std::string value = "test-import-scope";

    return value;
}

void require(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void write(const std::filesystem::path &file, std::string_view bytes) {
    ensure_private_directory(file.parent_path());
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(bool(output), "write fixture file");
}
} // namespace

int main(int argc, char **argv) try {
    if (argc > 1) {
        const auto *env = std::getenv("VOYEMU_ORIGINALS_DIR");

        if (std::string_view(argv[1]) == "devices") {
            require(!env || !*env, "fake adb inherited the stale kit");
            std::cout << "test-device\tdevice\n";
        } else {
            require(env && std::string_view(env) == argv[1], "child inherited the wrong kit");
        }

        return 0;
    }

    const auto root = std::filesystem::absolute(".local/build/tmp") /
                      ("import-scope-" + random_token());
    ensure_private_directory(root);
    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{root};
    const auto cache = root / ".local/profiles", retained = cache / profile();
    const auto pin = retained / "originals/One.apk";
    const auto base = retained / "system-base/system.img";
    const auto receipt = retained / "owner-inputs.json";
    const auto nested = retained / "survey/owner-inputs.json";
    const auto prior = retained / "native-inputs.json";
    const auto kit = root / "library" / profile() / "payload/originals";
    const std::string bytes = "synthetic package";
    const auto sha = sha256_bytes(bytes);
    write_private_json(root / "profiles" / profile() / "profile.json",
                       {{"schema", 1},
                        {"original",
                         {{"One",
                           {{"file", "One.apk"},
                            {"bytes", bytes.size()},
                            {"sha256", sha},
                            {"source", {{"package", "com.example.one"}}}}}}}});
    write(kit / "One.apk", bytes);
    write(kit.parent_path() / "qnx/test.img", bytes);
    write_private_json(root / "profiles" / profile() / "profile-qnx.json",
                       {{"schema", 1},
                        {"originals", {{"test.img", {{"file", "test.img"}, {"sha256", sha}}}}}});
    write_private_json(root / "library" / profile() / "fetch.json",
                       {{"schema", 1},
                        {"profile", profile()},
                        {"format", "voyemu-prepared-profile"},
                        {"files", Json::array({Json{{"path", "originals/One.apk"},
                                                    {"sha256", sha},
                                                    {"bytes", bytes.size()},
                                                    {"role", "android-original"}},
                                               Json{{"path", "qnx/test.img"},
                                                    {"sha256", sha},
                                                    {"bytes", bytes.size()},
                                                    {"role", "qnx-original"}}})}});
    write(prior, "before");
    write(nested, "before");
    ensure_private_directory(retained / "originals/empty");
    std::string errors;
    const auto check = [&](bool ok, const char *reason) {
        if (!ok) {
            errors += std::string(reason) + "\n";
        }
    };
    const auto program = std::filesystem::canonical(argv[0]);
    const auto alternative = root / "other-library" / profile();
    ensure_private_directory(alternative.parent_path());
    std::filesystem::copy(root / "library" / profile(), alternative,
                          std::filesystem::copy_options::recursive);

    for (const auto &stale : {alternative / "payload/originals", root / "broken"}) {
        require(os::set_environment_variable("VOYEMU_ORIGINALS_DIR", stale.string()),
                "set conflicting source");
        try {
            const cli::ImportIntermediates owner(root, profile());
            check(external_profile_originals_directory(root, profile()).empty(),
                  "local import read the environment");
            check(cli::resolve_command_device(program, root) == "test-device", "fake adb failed");
        } catch (const std::exception &error) {
            check(false, error.what());
        }

        {
            const cli::ImportIntermediates reader(root, profile(), kit);
            check(external_profile_originals_directory(root, profile()) == kit, "kit not selected");
            ProcessSpec child;
            child.executable = program;
            child.arguments = {kit.string()};
            child.directory = root;
            const auto result = execute(child, 10000, 4096);
            check(!result.exit_code && !result.timed_out, "child did not inherit selected kit");
        }
        check(std::getenv("VOYEMU_ORIGINALS_DIR") &&
                      std::string(std::getenv("VOYEMU_ORIGINALS_DIR")) == stale.string(),
              "environment not restored");
    }

    require(os::set_environment_variable("VOYEMU_ORIGINALS_DIR", ""), "clear fixture environment");
    {
        const cli::ImportIntermediates owner(root, profile());
        // Another publisher wins the exact same names. None of these came from our importer.
        write(pin, bytes);
        write(receipt, "foreign");
        write(base, "foreign");
        write(retained / "fetch-foreign.json", "foreign");
        check(!os::FileLock(cache / (profile() + ".fetch.lock"), true).held(),
              "second writer entered during consumption");
        bool busy = false;
        try {
            const cli::ImportIntermediates second(root, profile());
        } catch (const VoyemuError &error) {
            busy = error.code() == "FETCH_BUSY";
        }

        check(busy, "overlapping command entered during consumption");
    }

    for (const auto &path : {pin, receipt, nested, prior, base, retained / "fetch-foreign.json",
                             retained / "originals/empty"}) {
        check(std::filesystem::exists(path), path.string().c_str());
    }

    check(os::FileLock(cache / (profile() + ".fetch.lock"), true).held(), "lock not released");
    const auto other = cache / "test-replacement";
    const auto stage = root / "publish";
    write(stage / "owner-inputs.json", "ours");
    write(stage / "system-base/system.img", "ours");
    write(stage / "system-base/manifest.tsv", "ours");
    write(stage / "originals/vendor/One.apk", "ours");
    {
        const cli::ImportIntermediates owner(root, "test-replacement");
        require(cli::ImportIntermediates::publish(stage, other), "temporary publication failed");
        std::filesystem::rename(other / "owner-inputs.json", root / "old-receipt");
        write(other / "owner-inputs.json", "ours");
        write(other / "system-base/system.img", "foreign");
        write(other / "system-base/owner-inputs.json", "foreign");
        std::filesystem::rename(other / "originals/vendor", root / "old-vendor");
        write(other / "originals/vendor/One.apk", "foreign");
    }
    check(std::filesystem::exists(other / "owner-inputs.json") &&
                  sha256_file(other / "system-base/system.img") == sha256_bytes("foreign") &&
                  std::filesystem::exists(other / "system-base/owner-inputs.json") &&
                  sha256_file(other / "originals/vendor/One.apk") == sha256_bytes("foreign") &&
                  !std::filesystem::exists(other / "system-base/manifest.tsv"),
          "cleanup removed a replacement or retained its own manifest");
    require(errors.empty(), errors.c_str());
    std::cout << "import ownership and source inheritance passed\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

#include "fetch_system_base.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "ext4_fixture.hpp"
#include "ext4_image.hpp"
#include "os/fs.hpp"
#include "process.hpp"
#include "system_base.hpp"
#include <fstream>
#include <functional>
#include <iostream>
using namespace voyemu;

static void check(bool value, const char *why) {
    if (!value) {
        throw std::runtime_error(why);
    }
}

static void write(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary);

    out << bytes;
    check(bool(out), "could not write a fixture file");
}

static std::string content(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), {}};
}

// The error code of call, or empty when it returns.
static std::string failure(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::exception &error) {
        return std::string(message_code(error.what()));
    }

    return {};
}

int main() {
    try {
        const auto root = std::filesystem::absolute(".local/build/tmp/fetch-system-base-test-" +
                                                    random_token());
        ensure_private_directory(root);
        const std::string profile = "test-system-base";
        // The archive image and the partition of the vehicle hold the same file system; the
        // partition is larger than the file system, so their bytes and SHA-256 differ.
        const auto archive = ext4_fixture::build(
                {{"/system/build.prop", "ro.build=1\n"}, {"/system/bin/logd", "logd"}});
        const auto partition = archive + std::string(64 * 1024, '\0');
        write(root / "archive.img", archive);
        const auto manifest = system_base_manifest_text(
                read_pinned_ext4_tree(root / "archive.img", sha256_bytes(archive)));
        Json definition = {{"android",
                            {{"system_base",
                              {{"manifest_sha256", sha256_bytes(manifest)},
                               {"removed_services", Json::array()}}}}}};
        // A differing pin stages nothing and keeps the image.
        auto other = definition;
        other["android"]["system_base"]["manifest_sha256"] = std::string(64, 'a');
        write(root / "vehicle.img", partition);
        check(failure([&] {
                  stage_system_base(other, profile, root / "vehicle.img", {}, "vehicle",
                                    root / "staged-other");
              }) == "SYSTEM_BASE" &&
                      !std::filesystem::exists(root / "staged-other") &&
                      std::filesystem::exists(root / "vehicle.img"),
              "a differing system base was staged");
        // The vehicle image with its own SHA-256 is the same base as the archive image.
        stage_system_base(definition, profile, root / "vehicle.img", {}, "vehicle",
                          root / "staged");
        const auto receipt = read_private_json(root / "staged/receipt.json");
        check(receipt.at("source") == "vehicle" &&
                      receipt.at("image_sha256") == sha256_bytes(partition) &&
                      receipt.at("image_bytes") == partition.size() &&
                      content(root / "staged/manifest.tsv") == manifest &&
                      content(root / "staged/system.img") == partition,
              "the vehicle system base differs from the archive base");
        // Publication replaces a retained base; a publication that fails returns the retained one.
        publish_system_base(root, profile, definition, root / "staged", root / "aside");
        const auto directory = android_system_base_directory(root, profile);
        check(resolve_android_system_base(root, profile, definition).has_value() &&
                      !std::filesystem::exists(root / "staged"),
              "the staged system base was not published");
        check(failure([&] {
                  publish_system_base(root, profile, definition, root / "missing",
                                      root / "aside-2");
              }) == "SYSTEM_BASE" &&
                      content(directory / "system.img") == partition &&
                      resolve_android_system_base(root, profile, definition).has_value(),
              "a failed publication lost the retained system base");
        std::filesystem::remove_all(root);
        std::cout << "system base staging and publication with rollback passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

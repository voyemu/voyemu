#include "java_toolchain.hpp"
#include "error.hpp"
#include "java_runtime.hpp"
#include "os/https.hpp"
#include "os/platform.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include "project_files.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <miniz.h>
#include <source_location>
#include <stdexcept>
using namespace voyemu;
namespace {
void check(bool value, const std::source_location where = std::source_location::current()) {
    if (!value) {
        throw std::runtime_error("Java toolchain check failed at " + std::to_string(where.line()) +
                                 ":" + std::to_string(where.column()));
    }
}

std::string read(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);

    check(bool(in));

    return std::string((std::istreambuf_iterator<char>(in)), {});
}

std::string zip(const std::map<std::string, std::string> &entries) {
    mz_zip_archive archive{};

    check(mz_zip_writer_init_heap(&archive, 0, 0));

    for (const auto &[name, bytes] : entries) {
        check(mz_zip_writer_add_mem(&archive, name.c_str(), bytes.data(), bytes.size(),
                                    MZ_DEFAULT_COMPRESSION));
    }

    void *data = nullptr;
    std::size_t size = 0;
    check(mz_zip_writer_finalize_heap_archive(&archive, &data, &size));
    std::string result(static_cast<const char *>(data), size);
    mz_zip_writer_end(&archive);

    return result;
}

void put(const std::filesystem::path &p, const std::string &value) {
    ensure_private_directory(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << value;
    out.close();
    check(bool(out));

    if (!os::host_windows && p.extension() == ".jar") {
        using P = std::filesystem::perms;
        std::filesystem::permissions(p, P::owner_read | P::owner_write);
    }
}

// A fixture checkout with one helper source and one library and the java-helper.zip of its pins.
void helper_installation_checks(const std::filesystem::path &scratch) {
    const auto root = scratch / "checkout";

    ensure_private_directory(root / "profiles");
    ensure_private_directory(root / "src/app");
    put(root / "src/prepare/JavaHelperBuild.java",
        "package com.voyemu.prepare;\n\npublic final class JavaHelperBuild {\n}\n");
    put(root / "src/prepare/java/com/voyemu/prepare/PreparationMain.java", "class A {}\n");
    const std::string library = "library", d8 = "d8", apksigner = "apksigner";
    write_private_json(
            root / "src/prepare/libraries.json",
            Json::array({{{"filename", "fixture.jar"}, {"sha256", sha256_bytes(library)}}}));
    write_private_json(root / "src/prepare/toolchain.json",
                       {{"libraries",
                         {{"d8", {{"sha256", sha256_bytes(d8)}}},
                          {"apksigner", {{"sha256", sha256_bytes(apksigner)}}}}}});
    put(tool_file(root, sha256_bytes(d8), ToolFile::jar), d8);
    put(tool_file(root, sha256_bytes(apksigner), ToolFile::jar), apksigner);
    const auto jar = zip({{"com/voyemu/prepare/PreparationMain.class", "class"}});
    const auto inputs = java_helper_source_inputs(root);
    check(!inputs.contains("sources") && inputs.contains("asset_sha256"));
    auto receipt = [&] {
        Json dependencies = Json::array();

        for (const auto &[file, bytes] :
             std::map<std::string, std::string>{{"lib/fixture.jar", library},
                                                {"lib/d8.jar", d8},
                                                {"lib/apksigner.jar", apksigner}}) {
            dependencies.push_back(
                    {{"file", file}, {"sha256", sha256_bytes(bytes)}, {"bytes", bytes.size()}});
        }

        return Json{{"schema", 1},
                    {"kind", "java-preparation-helper"},
                    {"java_release", 25},
                    {"jar", "voyemu-java-helper.jar"},
                    {"sha256", sha256_bytes(jar)},
                    {"bytes", jar.size()},
                    {"dependencies", dependencies}}
                .dump();
    };
    const auto asset = zip({{"voyemu-java-helper.jar", jar},
                            {"build-receipt.json", receipt()},
                            {"lib/fixture.jar", library}});
    const Json pin = {{"url", "https://github.com/voyemu/voyemu/releases/download/java-helper-0/"
                              "java-helper.zip"},
                      {"sha256", sha256_bytes(asset)}};
    auto selected = inputs;
    selected["asset_sha256"] = sha256_bytes(asset);
    const auto folder = java_helper_directory(root, sha256_bytes(selected.dump()));
    int served = 0;
    auto serve = [&](const std::string &bytes) {
        return DownloadTransport([&served, bytes](const DownloadPin &, const DownloadSink &sink) {
            ++served;
            sink(bytes);
        });
    };
    const DownloadTransport missing = [](const DownloadPin &, const DownloadSink &) {
        throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
    };
    auto clear = [&] {
        std::filesystem::remove_all(folder);
        std::filesystem::remove(tool_file(root, sha256_bytes(asset)));
        served = 0;
    };
    auto failure = [](const std::function<void()> &action) {
        try {
            action();
        } catch (const std::exception &error) {
            return std::string(error.what());
        }

        return std::string();
    };

    // A rejected shared writer must not even create the per-helper build lock.
    const auto writer = pinned_asset_cache(root) / "download.lock";
    check(!std::filesystem::exists(writer));
    put(writer, "foreign");
    const auto rejected_writer = [&] {
        const auto before = cache_file_identity(writer);
        check(!failure([&] {
                   install_java_helper(root, pin, false, 0, serve(asset));
               }).empty() &&
              cache_file_identity(writer) == before && read(writer) == "foreign");
    };
    rejected_writer();
    check(served == 0 && !std::filesystem::exists(folder) &&
          !std::filesystem::exists(folder.string() + ".lock"));
    std::filesystem::remove(writer);

    // A checkout installs the pinned asset and adds the SDK JARs; nothing is compiled.
    check(install_java_helper(root, pin, false, 0, serve(asset)) == folder && served == 1);
    check(checked_tool_stamp(writer, ToolMode::private_data).bytes == 0);
    put(writer, "foreign");
    rejected_writer();
    check(served == 1);
    std::filesystem::resize_file(writer, 0);
    check(read(tool_file(root, sha256_bytes(d8), ToolFile::jar)) == d8 &&
          read(tool_file(root, sha256_bytes(apksigner), ToolFile::jar)) == apksigner &&
          read(folder / "voyemu-java-helper.jar") == jar &&
          !read_private_json(folder / "toolchain-receipt.json").contains("inputs") &&
          !read_private_json(folder / "build-receipt.json").contains("sources"));
    check(install_java_helper(root, pin, true, 0, missing) == folder && served == 1);
    check(!std::filesystem::exists(folder / "lib") &&
          !std::filesystem::exists(root / ".local/toolchains/downloads"));
    const auto shared = tool_file(root, sha256_bytes(library), ToolFile::jar);
    const auto identity = cache_file_identity(shared);
    check(install_java_helper(root, pin, true, 0, missing) == folder &&
          cache_file_identity(shared) == identity);
    const auto platform = tool_file(root, sha256_bytes(library), ToolFile::platform);
    publish_tool_bytes(root, platform, library, sha256_bytes(library));
    check(platform == shared && cache_file_identity(shared) == identity);

    if (!os::host_windows) {
        std::filesystem::permissions(shared, std::filesystem::perms::all);
        const auto changed = cache_file_identity(shared);
        check(!failure([&] {
                   install_java_helper(root, pin, true, 0, missing);
               }).empty() &&
              cache_file_identity(shared) == changed);
        std::filesystem::permissions(shared, std::filesystem::perms::owner_read |
                                                     std::filesystem::perms::owner_write);
    }

    std::filesystem::create_hard_link(shared, root / "second-link");
    check(!failure([&] {
               install_java_helper(root, pin, true, 0, missing);
           }).empty());
    std::filesystem::remove(root / "second-link");
    check(read(shared) == library && std::filesystem::hard_link_count(shared) == 1);
    // An unpublished asset is missing, and offline nothing is installed without a cached asset.
    clear();
    check(failure([&] {
              install_java_helper(root, pin, false, 0, missing);
          }).starts_with("ASSET_MISSING:") &&
          !std::filesystem::exists(folder));
    check(failure([&] {
              install_java_helper(root, pin, true, 0, missing);
          }).starts_with("DOWNLOAD_OFFLINE:") &&
          !std::filesystem::exists(folder));
    // Output corruption and external dependency changes are still rejected.
    check(install_java_helper(root, pin, false, 0, serve(asset)) == folder);
    put(folder / "voyemu-java-helper.jar", "changed");
    check(!failure([&] {
               install_java_helper(root, pin, true, 0, missing);
           }).empty());
    put(folder / "voyemu-java-helper.jar", jar);
    put(tool_file(root, sha256_bytes(library), ToolFile::jar), "changed dependency");
    check(!failure([&] {
               install_java_helper(root, pin, true, 0, missing);
           }).empty());
    put(tool_file(root, sha256_bytes(library), ToolFile::jar), library);
    const auto ownership = read_private_json(folder / "toolchain-receipt.json");
    auto foreign = ownership;
    foreign["fingerprint"] = std::string(64, '0');
    write_private_json(folder / "toolchain-receipt.json", foreign);
    check(!failure([&] {
               install_java_helper(root, pin, true, 0, missing);
           }).empty());
    std::filesystem::remove(folder / "toolchain-receipt.json");
    put(folder / "foreign.txt", "preserve this file");
    check(!failure([&] {
               install_java_helper(root, pin, true, 0, missing);
           }).empty() &&
          !std::filesystem::exists(folder / "toolchain-receipt.json") &&
          read(folder / "foreign.txt") == "preserve this file");
    write_private_json(folder / "toolchain-receipt.json", ownership);
    std::filesystem::remove(folder / "foreign.txt");
    // A changed helper source keeps the pinned helper: only a new asset pin changes it.
    put(root / "src/prepare/java/com/voyemu/prepare/PreparationMain.java", "class C {}\n");
    check(java_helper_source_inputs(root) == inputs &&
          install_java_helper(root, pin, true, 0, missing) == folder);
    // A download that differs from the pin is rejected.
    const auto installation = scratch / "installed-helper";
    ensure_private_directory(installation);
    int installed_downloads = 0;
    const auto bad_asset = DownloadTransport([&](const DownloadPin &, const DownloadSink &sink) {
        ++installed_downloads;
        sink("not the pinned asset");
    });
    check(failure([&] {
              install_java_helper(installation, pin, false, 0, bad_asset);
          }).starts_with("DOWNLOAD_SHA:") &&
          installed_downloads == 1);
    std::cout << "PASS helper asset install/reuse, missing asset, output/dependency guards\n";
}

// The dependency fixture uses prepared external JARs; the destination has no sources or JDK.
void installed_helper_checks(const std::filesystem::path &source_root) {
    // The impostor root lives in the runner's private TMPDIR, never in the checkout.
    const auto root = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                      ("installed-helper-test-" + random_token());

    ensure_private_directory(root);
    std::map<std::string, std::string> entries;
    Json dependencies = Json::array();
    auto add = [&](const std::string &name, const std::filesystem::path &file,
                   const std::string &expected, bool sdk) {
        const auto value = read(file);
        check(sha256_bytes(value) == expected);
        dependencies.push_back(
                {{"file", "lib/" + name}, {"sha256", expected}, {"bytes", value.size()}});

        if (sdk) {
            const auto copy = tool_file(root, expected, ToolFile::jar);
            ensure_private_directory(copy.parent_path());
            std::filesystem::copy_file(file, copy);
        } else {
            entries["lib/" + name] = value;
        }
    };

    for (const auto &library : project_file_json(root, "src/prepare/libraries.json", 256 * 1024)) {
        const auto name = library.at("filename").get<std::string>();
        add(name, tool_file(source_root, library.at("sha256").get<std::string>(), ToolFile::jar),
            library.at("sha256").get<std::string>(), false);
    }

    const auto tools = project_file_json(root, "src/prepare/toolchain.json", 256 * 1024);

    for (const auto *name : {"d8", "apksigner"}) {
        const auto file = std::string(name) + ".jar";
        add(file,
            tool_file(source_root, tools.at("libraries").at(name).at("sha256").get<std::string>(),
                      ToolFile::jar),
            tools.at("libraries").at(name).at("sha256").get<std::string>(), true);
    }

    const auto jar = zip({{"com/voyemu/prepare/PreparationMain.class", "fixture entrypoint"}});
    entries["voyemu-java-helper.jar"] = jar;
    entries["build-receipt.json"] = Json{
            {"schema", 1},
            {"kind", "java-preparation-helper"},
            {"java_release", 25},
            {"jar", "voyemu-java-helper.jar"},
            {"sha256", sha256_bytes(jar)},
            {"bytes", jar.size()},
            {"dependencies", dependencies}}.dump();
    const auto asset = zip(entries);
    const Json pin = {{"url", "https://fixture.invalid/java-helper.zip"},
                      {"sha256", sha256_bytes(asset)}};
    int downloads = 0;
    DownloadTransport serve = [&](const DownloadPin &, const DownloadSink &sink) {
        ++downloads;
        sink(asset);
    };
    const auto folder = install_java_helper(root, pin, false, 0, serve);
    check(downloads == 1 && !std::filesystem::exists(root / "src") &&
          !std::filesystem::exists(root / ".local/toolchains/jdk") &&
          read(folder / "voyemu-java-helper.jar") == jar);
    const auto owner = read_private_json(folder / "toolchain-receipt.json");
    check(!owner.contains("inputs") && owner.at("helper_sha256") == sha256_bytes(jar));
    check(install_java_helper(root, pin, true, 0, {}) == folder && downloads == 1);
    // A ready launcher inside a checkout uses the asset as well.
    ensure_private_directory(root / "profiles");
    ensure_private_directory(root / "src/app");
    ensure_private_directory(root / "src/prepare");

    for (const auto *file : {"libraries.json", "toolchain.json"}) {
        std::filesystem::copy_file(source_root / "src/prepare" / file, root / "src/prepare" / file);
    }

    ensure_private_directory(root / "src/prepare/java/com/voyemu/prepare");
    {
        std::ofstream source(root / "src/prepare/java/com/voyemu/prepare/PreparationMain.java");
        source << "This fixture is never compiled.\n";
        check(bool(source));
    }
    check(project_source_checkout(root));
    check(java_helper_source_inputs(root).contains("asset_sha256"));
    std::filesystem::remove_all(folder);
    const auto checkout_folder = install_java_helper(root, pin, false, 0, serve);
    check(checkout_folder == folder && downloads == 1);
    std::filesystem::remove_all(folder);
    std::filesystem::remove(tool_file(root, sha256_bytes(asset)));
    const DownloadTransport missing = [](const DownloadPin &, const DownloadSink &) {
        throw os::HttpsFailure(os::HttpsFailure::Kind::status, 404, "fixture");
    };
    bool rejected = false;
    try {
        install_java_helper(root, pin, false, 0, missing);
    } catch (const std::exception &error) {
        rejected = std::string(error.what()).starts_with("ASSET_MISSING:");
    }

    check(rejected);
    const DownloadTransport unreachable = [](const DownloadPin &, const DownloadSink &) {
        throw os::HttpsFailure(os::HttpsFailure::Kind::unreachable, 0, "fixture");
    };
    bool network = false;
    try {
        install_java_helper(root, pin, false, 0, unreachable);
    } catch (const std::exception &error) {
        network = std::string(error.what()).starts_with("DOWNLOAD_HTTP: no connection");
    }

    check(network);
    std::filesystem::remove_all(root);
    std::cout << "PASS pinned helper installed/reused with or without checkout, no JDK/recipe\n";
}

// The pinned helper prepares only when its pin declares the signing check, and builds a selected
// target only when its pin declares profile targets.
void pin_requirement_checks() {
    auto failure = [](const std::function<void()> &action) {
        try {
            action();
        } catch (const std::exception &error) {
            return std::string(error.what());
        }

        return std::string();
    };
    const Json unchecked_helper = Json::object();
    const Json checked_helper = {{"signingIdentitySchema", 1}};
    auto target_helper = checked_helper;

    target_helper["profileTargetSchema"] = 1;
    check(java_helper_checks_signing(checked_helper) &&
          !java_helper_checks_signing(unchecked_helper) &&
          !java_helper_checks_signing({{"signingIdentitySchema", 2}}));
    check(failure([&] {
              require_java_helper_signing(unchecked_helper);
          })
                  .starts_with("JAVA_HELPER_ASSET_MISSING: the pinned helper does not check the "
                               "platform signing identity"));
    require_java_helper_signing(checked_helper);
    require_java_helper_target(checked_helper, false);
    check(failure([&] {
              require_java_helper_target(checked_helper, true);
          }).find("does not support profile build targets") != std::string::npos);
    require_java_helper_target(target_helper, true);
    require_java_helper_signing(embedded_toolchain_manifest().at("javaHelper"));
    require_java_helper_target(embedded_toolchain_manifest().at("javaHelper"), true);
    std::cout << "PASS helper pin requirements\n";
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--installed-asset-fixture") {
            installed_helper_checks(std::filesystem::canonical(argv[2]));

            return 0;
        }

        check(argc == 1);
        pin_requirement_checks();
        bool failed = false;
        try {
            ensure_java_preparation_tools("relative", true, 0);
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed);
        check(failed);
        // Both publication scratch spaces live in the runner's private TMPDIR, never in the
        // checkout.
        const auto temporary = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                               ("java-helper-publication-test-" + random_token());
        ensure_private_directory(temporary);
        const auto input = temporary / "input.jar", link = temporary / "shared.jar";
        {
            std::ofstream out(input);
            out << "immutable pinned payload";
        }
        const auto input_pin = sha256_file(input);
        std::filesystem::create_hard_link(input, link);
        check(java_toolchain_input_sha256(input) == input_pin &&
              java_toolchain_input_sha256(link) == input_pin);

        // POSIX keeps a root-owned system tool at /usr/bin/env.
        if (!voyemu::os::host_windows) {
            // A system JDK is installed root-owned; its executables are immutable inputs too.
            const std::filesystem::path system_tool = "/usr/bin/env";
            check(java_toolchain_input_sha256(system_tool) == sha256_file(system_tool));
        }

        bool cache_rejected = false;
        try {
            cache_file_identity(input);
        } catch (const std::exception &) {
            cache_rejected = true;
        }

        check(cache_rejected);
        auto rejects_input = [&](const std::filesystem::path &path, std::uint64_t bound,
                                 const std::function<void()> &change = {}) {
            bool rejected = false;
            try {
                java_toolchain_input_sha256(path, bound, change);
            } catch (const std::exception &) {
                rejected = true;
            }

            check(rejected);
        };
        rejects_input(input, 1);

        // Creating a symbolic link needs a privilege on Windows.
        if (!voyemu::os::host_windows) {
            const auto symlink = temporary / "linked.jar";
            std::filesystem::create_symlink(input, symlink);
            rejects_input(symlink, 1024);
        }

        rejects_input(input, 1024, [&] {
            std::ofstream out(link);
            out << "changed pinned payload";
        });
        check(java_toolchain_input_sha256(input) != input_pin);
        rejects_input(input, 1024, [&] {
            std::filesystem::remove(input);
            std::ofstream out(input);
            out << "changed pinned payload";
        });
        const auto stage = temporary / "stage", destination = temporary / "published";
        ensure_private_directory(stage);
        put(stage / "voyemu-java-helper.jar", "bounded test payload");
        put(stage / "build-receipt.json", "{}\n");
        const Json owner = {{"helper_sha256", sha256_file(stage / "voyemu-java-helper.jar")},
                            {"build_receipt_sha256", sha256_file(stage / "build-receipt.json")}};
        // A builder interruption before the ownership receipt never exposes a final cache
        // directory.
        check(!std::filesystem::exists(destination) &&
              !std::filesystem::exists(stage / "toolchain-receipt.json"));
        auto bad = owner;
        bad["helper_sha256"] = std::string(64, '0');
        failed = false;
        try {
            publish_java_helper_directory(stage, destination, bad);
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed && !std::filesystem::exists(destination) &&
              std::filesystem::exists(stage / "voyemu-java-helper.jar") &&
              !std::filesystem::exists(stage / "toolchain-receipt.json"));
        publish_java_helper_directory(stage, destination, owner);
        check(!std::filesystem::exists(stage) &&
              read_private_json(destination / "toolchain-receipt.json") == owner);
        const auto second = temporary / "second";
        ensure_private_directory(second);
        put(second / "voyemu-java-helper.jar", "bounded test payload");
        put(second / "build-receipt.json", "{}\n");
        failed = false;
        try {
            publish_java_helper_directory(second, destination, owner);
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed && std::filesystem::exists(second / "voyemu-java-helper.jar") &&
              read_private_json(destination / "toolchain-receipt.json") == owner);
        const auto late_stage = temporary / "late-stage",
                   late_destination = temporary / "late-destination";
        ensure_private_directory(late_stage);
        put(late_stage / "voyemu-java-helper.jar", "bounded test payload");
        put(late_stage / "build-receipt.json", "{}\n");
        failed = false;
        try {
            publish_java_helper_directory(late_stage, late_destination, owner, [&] {
                std::filesystem::create_directory(late_destination);
            });
        } catch (const std::exception &) {
            failed = true;
        }

        check(failed && std::filesystem::is_directory(late_destination) &&
              std::filesystem::is_empty(late_destination) &&
              read_private_json(late_stage / "toolchain-receipt.json") == owner);
        std::filesystem::remove_all(temporary);
        const auto scratch = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                             ("java-helper-install-test-" + random_token());
        ensure_private_directory(scratch);
        helper_installation_checks(scratch);
        std::filesystem::remove_all(scratch);
        std::cout << "Java helper path guards passed; no compiler/download/process executed\n";

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}

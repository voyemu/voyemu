#include "deps.hpp"
#include "deps_replace.hpp"
#include "deps_test_host.hpp"
#include "native_ndk_fixture.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "os/process.hpp"
#include "process.hpp"
#include "sdk_archive.hpp"
#include "zip_archive.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// Sets an environment variable for this process; an empty value removes it.
// The leading bytes of an executable in this host's format.
static std::string native_magic() {
    if (os::executable_format == "PE") {
        return "MZ";
    }

    return os::executable_format == "Mach-O" ? std::string("\xcf\xfa\xed\xfe", 4)
                                             : std::string("\177ELF", 4);
}

static void set_environment(const char *name, const std::string &value) {
    os::set_environment_variable(name, value);
}

static void runtime_binding_checks(const std::filesystem::path &root) {
    const auto sdk = root / "runtime-sdk";
    auto put = [](const std::filesystem::path &path, const std::string &bytes) {
        ensure_private_directory(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    };

    const std::string binary = native_magic() + "native runtime fixture";
    std::vector<NativeDependency> recipe;
    Json components = Json::array();

    for (const auto *target : {"platform-tools", "emulator"}) {
        const auto archive = root / (std::string(target) + ".zip"),
                   receipt = root / (std::string(target) + "-audit.json"), directory = sdk / target;
        put(archive, std::string("pinned archive fixture ") + target);
        put(directory / "source.properties", "Pkg.Revision=1\n");
        put(directory / "tool", binary);

        if (!os::host_windows) {
            std::filesystem::permissions(directory / "tool", std::filesystem::perms::owner_all);
        }

        std::vector<const char *> names{"source.properties", "tool"};

        if (std::string_view(target) == "platform-tools") {
            put(directory / "adb.exe", binary);
            put(directory / "mke2fs.exe", binary);
            put(directory / "mke2fs.conf", "fixed formatter config");
            names.insert(names.end(), {"adb.exe", "mke2fs.exe", "mke2fs.conf"});
        }

        Json files = Json::array();
        std::uint64_t total = 0;

        for (const auto *name : names) {
            const auto file = directory / name;
            const auto size = std::filesystem::file_size(file);
            files.push_back({{"path", name}, {"bytes", size}, {"sha256", sha256_file(file)}});
            total += size;
        }

        const auto pin = sha256_file(archive);
        write_private_json(receipt, {{"schema", 1},
                                     {"kind", "audited-native-sdk-component"},
                                     {"archive_sha256", pin},
                                     {"archive_bytes", std::filesystem::file_size(archive)},
                                     {"files", files},
                                     {"bytes", total},
                                     {"copied_bytes", 0}});
        components.push_back({{"target", target},
                              {"archive", archive.string()},
                              {"receipt", receipt.string()},
                              {"receipt_sha256", sha256_file(receipt)}});
        recipe.push_back(
                {target, "1", {"https://fixture.invalid/pinned.zip", pin, 1024}, {"tool"}});
    }

    Json binding = {{"schema", 1},
                    {"host", native_dependency_host()},
                    {"sdk_root", sdk.string()},
                    {"components", components}};
    const auto valid = verify_native_runtime_dependencies(sdk, binding, recipe);
    check(valid.at("ready") == true && valid.at("files") == 7 && valid.at("copied_bytes") == 0,
          "runtime SDK audit receipt rejected");
    auto rejects_binding = [&](const Json &candidate) {
        bool rejected = false;
        try {
            verify_native_runtime_dependencies(sdk, candidate, recipe);
        } catch (...) {
            rejected = true;
        }

        check(rejected, "invalid runtime SDK binding accepted");
    };
    auto bad = binding;
    bad["host"] = "foreign";
    rejects_binding(bad);
    bad = binding;
    bad["components"][0]["receipt_sha256"] = std::string(64, '0');
    rejects_binding(bad);
    const auto tool = sdk / "emulator/tool";
    put(tool, "changed runtime");
    rejects_binding(binding);
    put(tool, binary);
    const auto alias = root / "tool-alias";
    std::filesystem::create_hard_link(tool, alias);
    rejects_binding(binding);
    std::filesystem::remove(alias);
    put(sdk / "emulator/extra", "unlisted");
    rejects_binding(binding);
    std::filesystem::remove(sdk / "emulator/extra");
    const auto archive = root / "emulator.zip";
    put(archive, "changed archive");
    rejects_binding(binding);
    put(archive, "pinned archive fixture emulator");
    check(verify_native_runtime_dependencies(sdk, binding, recipe).at("ready") == true,
          "restored runtime SDK audit changed");
    const auto platform = sdk / "platform-tools";
    std::filesystem::remove(platform / "adb.exe");
    rejects_binding(binding);
    const auto launch = verify_native_runtime_dependencies(sdk, binding, recipe,
                                                           RuntimeSdkUse::launch);
    check(launch.at("files") == 2 && launch.at("components").size() == 1,
          "ready launch still requires platform-tools");
    std::filesystem::remove_all(platform);
    check(verify_native_runtime_dependencies(sdk, binding, recipe, RuntimeSdkUse::launch)
                          .at("files") == 2,
          "missing platform-tools blocked ready launch");
    put(sdk / "emulator/extra", "unlisted");
    bool rejected = false;
    try {
        verify_native_runtime_dependencies(sdk, binding, recipe, RuntimeSdkUse::launch);
    } catch (...) {
        rejected = true;
    }

    check(rejected, "ready launch accepted an unaudited emulator file");
}

// Writes an installed SDK of recipe with its receipt into project and returns its files.
static Json installed_sdk_fixture(const std::filesystem::path &project,
                                  const std::vector<NativeDependency> &recipe) {
    const auto sdk = project / ".local/toolchains/native-sdk";
    auto put = [](const std::filesystem::path &file, const std::string &text) {
        ensure_private_directory(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    const std::string binary = native_magic() + "fixture";
    Json receipt = {
            {"schema", 1}, {"host", native_dependency_host()}, {"components", Json::array()}};

    for (const auto &component : recipe) {
        put(sdk / component.target / "source.properties",
            "Pkg.Revision=" + component.revision + "\n");

        for (const auto &executable : component.executables) {
            const auto file = sdk / component.target / executable;
            put(file, binary);

            if (!os::host_windows) {
                std::filesystem::permissions(file, std::filesystem::perms::owner_all);
            }
        }

        receipt["components"].push_back({{"target", component.target},
                                         {"revision", component.revision},
                                         {"archive_sha256", component.pin.sha256}});
    }

    Json files = Json::array();

    for (const auto &entry : std::filesystem::recursive_directory_iterator(sdk)) {
        if (entry.is_regular_file()) {
            files.push_back({{"path", entry.path().lexically_relative(sdk).generic_string()},
                             {"bytes", entry.file_size()},
                             {"sha256", sha256_file(entry.path())}});
        }
    }

    std::sort(files.begin(), files.end(), [](const Json &a, const Json &b) {
        return a.at("path").get<std::string>() < b.at("path").get<std::string>();
    });
    receipt["files"] = files.size();
    receipt["tree_sha256"] = sha256_bytes(files.dump());
    write_private_json(sdk / "native-deps.json", receipt);

    return files;
}

// deps installs no NDK and no CMake, while an SDK of an earlier launcher that holds them stays
// verified with the exact recipes that its receipt names.
static void retired_component_checks(const std::filesystem::path &root) {
    const auto host = native_dependency_host();
    const auto current = native_dependencies(host), retired = retired_native_dependencies(host);
    const auto with = [&](const std::vector<std::string> &prefixes) {
        auto recipe = current;

        for (const auto &component : retired) {
            for (const auto &prefix : prefixes) {
                if (component.target.starts_with(prefix)) {
                    recipe.push_back(component);
                }
            }
        }

        return recipe;
    };

    for (const auto &[name, recipe] : std::map<std::string, std::vector<NativeDependency>>{
                 {"ndk-cmake", with({"ndk/", "cmake/"})},
                 {"ndk", with({"ndk/"})},
                 {"cmake", with({"cmake/"})}}) {
        const auto project = root / ("retired-" + name);
        ensure_private_directory(project);
        const auto files = installed_sdk_fixture(project, recipe);
        const auto installed = install_native_dependencies(project, true, 0);
        check(installed.at("cached") == true && installed.at("files") == files.size(),
              "SDK of an earlier launcher with retired components rejected");
    }

    // An SDK whose receipt names another pin, as after a pin update of the launcher, is installed
    // again from the current pins; offline without their archives it stays as it was.
    auto changed = with({"cmake/"});
    changed.back().pin.sha256 = std::string(64, '0');
    const auto project = root / "retired-changed";
    ensure_private_directory(project);
    installed_sdk_fixture(project, changed);
    const auto receipt = sha256_file(project / ".local/toolchains/native-sdk/native-deps.json");
    bool reinstalled = false;
    try {
        install_native_dependencies(project, true, 0);
    } catch (const std::exception &error) {
        reinstalled = std::string_view(error.what()).starts_with("DOWNLOAD_OFFLINE:");
    }

    check(reinstalled, "SDK of another pin not installed again");
    check(sha256_file(project / ".local/toolchains/native-sdk/native-deps.json") == receipt,
          "failed reinstall changed the installed SDK");
}

static void separate_ndk_checks(const std::filesystem::path &root) {
    const auto project = root / "separate-ndk", sdk = project / ".local/toolchains/native-sdk";
    const auto host = native_dependency_host();
    const auto files = installed_sdk_fixture(project, native_dependencies(host));
    const auto receipt = sha256_file(sdk / "native-deps.json");
    const auto recipe = retired_native_dependencies(host).front();
    const auto ndk = sdk / recipe.target;
    const auto rejected = [&](const char *message) {
        bool failed = false;
        try {
            install_native_dependencies(project, true, 0);
        } catch (const VoyemuError &error) {
            failed = error.code() == "DEPS_NDK_AUDIT" || error.code() == "DEPS_TREE" ||
                     error.code() == "DEPS_INSTALL";
        }

        check(failed && sha256_file(sdk / "native-deps.json") == receipt, message);
    };

    check(verified_native_sdk_files(sdk) == files, "ordinary three-component SDK rejected");
    ensure_private_directory(ndk);
    rejected("empty separate NDK accepted");
    std::ofstream(ndk / "source.properties") << "Pkg.Revision = " << recipe.revision << '\n';
    rejected("NDK revision without the pinned upstream payload accepted");
    std::filesystem::remove_all(ndk);
    const auto other = sdk / "ndk/other";
    ensure_private_directory(other);
    rejected("additional NDK version accepted");
    std::filesystem::remove(other);
    std::ofstream(sdk / "ndk/extra") << "unlisted";
    rejected("extra file beside the NDK accepted");
    std::filesystem::remove(sdk / "ndk/extra");

    if (!os::host_windows) {
        std::filesystem::create_directory_symlink(sdk / "emulator", ndk);
        rejected("linked NDK root accepted");
        std::filesystem::remove(ndk);
        ensure_private_directory(ndk);
        std::filesystem::create_directory_symlink(".", ndk / "alias");
        rejected("alias to the NDK root accepted");
        std::filesystem::remove(ndk / "alias");
        std::filesystem::create_symlink("../../native-deps.json", ndk / "alias");
        rejected("NDK alias leaving the inventory accepted");
        std::filesystem::remove(ndk / "alias");
        std::ofstream(ndk / "tool") << "fixture";
        std::filesystem::create_hard_link(ndk / "tool", ndk / "alias");
        rejected("hard-linked NDK entry accepted");
        std::filesystem::remove_all(ndk);
    }

    std::filesystem::remove(sdk / "ndk");
    check(verified_native_sdk_files(sdk) == files, "SDK changed by separate NDK audit");
}

static void installed_metadata_checks(const std::filesystem::path &root) {
    const auto project = root / "metadata-project", sdk = project / ".local/toolchains/native-sdk";

    ensure_private_directory(project);
    auto put = [](const std::filesystem::path &file, const std::string &text) {
        ensure_private_directory(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    const auto recipe = native_dependencies(native_dependency_host());
    const auto files = installed_sdk_fixture(project, recipe);
    check(install_native_dependencies(project, true, 0).at("ready") == true,
          "baseline installed fixture rejected");

    if (!os::host_windows) {
        for (const auto &component : recipe) {
            for (const auto &name : component.executables) {
                const auto tool = sdk / component.target / name;
                const auto mode = std::filesystem::perms::owner_read |
                                  std::filesystem::perms::owner_write;
                std::filesystem::permissions(tool, mode);
                bool refused = false;
                try {
                    install_native_dependencies(project, true, 0);
                } catch (const VoyemuError &error) {
                    refused = error.code() == "DEPS_EXECUTABLE";
                }

                check(refused && std::filesystem::status(tool).permissions() == mode,
                      "a non-executable SDK tool was accepted or repaired on reuse");
                std::filesystem::permissions(tool, std::filesystem::perms::owner_all);
            }
        }
    }

    const std::string metadata =
            R"XML(<?xml version="1.0" encoding="UTF-8" standalone="yes"?><ns2:repository xmlns:ns2="http://schemas.android.com/repository/android/common/02" xmlns:ns3="http://schemas.android.com/repository/android/common/01" xmlns:ns4="http://schemas.android.com/repository/android/generic/01" xmlns:ns5="http://schemas.android.com/repository/android/generic/02" xmlns:ns6="http://schemas.android.com/sdk/android/repo/addon2/01" xmlns:ns7="http://schemas.android.com/sdk/android/repo/addon2/02" xmlns:ns8="http://schemas.android.com/sdk/android/repo/addon2/03" xmlns:ns9="http://schemas.android.com/sdk/android/repo/repository2/01" xmlns:ns10="http://schemas.android.com/sdk/android/repo/repository2/02" xmlns:ns11="http://schemas.android.com/sdk/android/repo/repository2/03" xmlns:ns12="http://schemas.android.com/sdk/android/repo/sys-img2/04" xmlns:ns13="http://schemas.android.com/sdk/android/repo/sys-img2/03" xmlns:ns14="http://schemas.android.com/sdk/android/repo/sys-img2/02" xmlns:ns15="http://schemas.android.com/sdk/android/repo/sys-img2/01"><license id="license-2AAB78AE" type="text"/><localPackage path="platform-tools" obsolete="false"><type-details xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="ns5:genericDetailsType"/><revision><major>36</major><minor>0</minor><micro>0</micro></revision><display-name>Android SDK Platform-Tools 36</display-name><uses-license ref="license-2AAB78AE"/></localPackage></ns2:repository>)XML";
    const auto file = sdk / "platform-tools/package.xml";
    put(file, metadata);
    check(install_native_dependencies(project, true, 0).at("files") == files.size(),
          "standard SDK-manager metadata changed pinned payload identity");
    // Another SDK-manager generation names fewer system image schemas.
    auto generation = metadata;

    for (const auto *schema :
         {R"( xmlns:ns12="http://schemas.android.com/sdk/android/repo/sys-img2/04")",
          R"( xmlns:ns15="http://schemas.android.com/sdk/android/repo/sys-img2/01")"}) {
        generation.erase(generation.find(schema), std::string_view(schema).size());
    }

    put(file, generation);
    check(install_native_dependencies(project, true, 0).at("files") == files.size(),
          "another SDK-manager generation rejected");
    auto rejects = [&]() {
        bool failed = false;
        try {
            install_native_dependencies(project, true, 0);
        } catch (...) {
            failed = true;
        }

        check(failed, "untrusted installed SDK data accepted");
    };

    // A descriptor of another revision than the installed one.
    auto other_revision = metadata;
    other_revision.replace(other_revision.find("<major>36</major>"), 17, "<major>35</major>");
    other_revision.replace(other_revision.find("Platform-Tools 36"), 17, "Platform-Tools 35");
    put(file, other_revision);
    rejects();

    for (const auto *needle : {"platform-tools", "<major>36</major>", "repository"}) {
        auto changed = metadata;
        changed.replace(changed.find(needle), std::string(needle).size(), "untrusted");
        put(file, changed);
        rejects();
    }

    put(file, std::string(4096, 'x'));
    rejects();
    put(file, metadata);
    const auto alias = project / "metadata-alias";
    std::filesystem::create_hard_link(file, alias);
    rejects();
    std::filesystem::remove(alias);
    std::filesystem::rename(file, alias);
    std::filesystem::create_symlink(alias, file);
    rejects();
    std::filesystem::remove(file);
    std::filesystem::rename(alias, file);
    with_foreign_write(file, rejects);
    put(sdk / "platform-tools/unlisted", "extra");
    rejects();
    std::filesystem::remove(sdk / "platform-tools/unlisted");
    put(sdk / "platform-tools/package.xml.other", metadata);
    rejects();
    std::filesystem::remove(sdk / "platform-tools/package.xml.other");
    check(install_native_dependencies(project, true, 0).at("ready") == true,
          "restored generated metadata rejected");
}

static void interrupt_replacement(const std::filesystem::path &project) {
    ProcessSpec command;

    command.executable = os::executable_path();
    command.arguments = {"--interrupt-sdk", project.string()};
    command.directory = project;
    command.output = project / "child.log";
    check(execute(command, 10000).exit_code == 42, "did not interrupt SDK publication");
}

static void pending_backup_checks(const std::filesystem::path &root) {
    const auto recipe = native_dependencies(native_dependency_host());

    for (const std::string mode : {"receipt", "file", "directory", "owner", "empty", "invalid-next",
                                   "other-recipe", "pending-recipe"}) {
        const auto project = root / mode / "committed", parent = project / ".local/toolchains";
        const auto sdk = parent / "native-sdk", backup = parent / "native-sdk.previous";
        const auto journal = parent / "native-sdk.replace.json";
        const auto component = backup / recipe.front().target;
        const auto file = component / "source.properties";
        installed_sdk_fixture(project, recipe);
        auto staged = recipe;

        if (mode == "other-recipe" || mode == "pending-recipe") {
            staged.front().pin.sha256 = std::string(64, '0');
        }

        installed_sdk_fixture(project / "stage", staged);
        const auto old = sdk_replace::identity(sdk);
        const auto next = sdk_replace::identity(project / "stage/.local/toolchains/native-sdk");
        interrupt_replacement(project);

        if (mode == "receipt" || mode == "pending-recipe") {
            std::filesystem::rename(backup / "native-deps.json", project / "saved");
            auto record = read_private_json(journal);
            record.erase("inventory");
            write_private_json(journal, record);
        } else if (mode == "file" || mode == "directory") {
            const auto path = mode == "file" ? file : component;
            std::filesystem::rename(path, project / "saved");
            std::filesystem::copy(project / "saved", path,
                                  std::filesystem::copy_options::recursive);
        } else if (mode == "owner") {
            write_private_json(backup / ".owner.json", {{"token", "foreign"}});
        } else if (mode == "empty") {
            ensure_private_directory(backup / "foreign");
        } else if (mode == "invalid-next") {
            std::ofstream(sdk / recipe.front().target / "source.properties") << "changed";
        }

        const auto record = sha256_file(journal), hash = sha256_file(file);

        if (mode == "invalid-next" || mode == "other-recipe" || mode == "pending-recipe") {
            bool refused = false;
            try {
                install_native_dependencies(project, true, 0);
            } catch (const std::exception &error) {
                refused = std::string(error.what()).find(backup.string()) != std::string::npos;
            }

            check(refused && (mode == "pending-recipe"
                                      ? !std::filesystem::exists(backup / "native-deps.json")
                                      : sdk_replace::identity(backup) == old &&
                                                !verified_native_sdk_files(backup).is_null()),
                  "unverified SDK endangered the only usable backup");
        } else {
            const auto result = install_native_dependencies(project, true, 0);
            const auto warning = result.at("warning").get<std::string>();
            check(result.at("cached") == true &&
                          warning.find(backup.string()) != std::string::npos &&
                          warning.find(journal.string()) != std::string::npos &&
                          (mode != "owner" ||
                           read_private_json(backup / ".owner.json").at("token") == "foreign") &&
                          (mode != "empty" || std::filesystem::is_empty(backup / "foreign")),
                  "ambiguous SDK backup not preserved with a diagnostic");
        }

        check(sdk_replace::identity(sdk) == next && sha256_file(journal) == record &&
                      sha256_file(file) == hash,
              "pending replacement changed during retry");
    }
}

static void changed_inventory_checks(const std::filesystem::path &root) {
    const auto recipe = native_dependencies(native_dependency_host());

    for (const bool restored : {false, true}) {
        for (const std::string change : {"owner", "object", "empty"}) {
            const auto project = root / (change + (restored ? "-restored" : "-backup"));
            const auto parent = project / ".local/toolchains", sdk = parent / "native-sdk";
            const auto backup = parent / "native-sdk.previous";
            const auto journal = parent / "native-sdk.replace.json";
            const auto stage = project / "stage/.local/toolchains/native-sdk";
            installed_sdk_fixture(project, recipe);
            installed_sdk_fixture(project / "stage", recipe);
            const auto old = sdk_replace::identity(sdk);
            const auto directory = restored ? sdk : backup;
            const auto marker = directory / ".owner.json";
            bool refused = false;
            try {
                sdk_replace::publish(sdk, stage, old, [&](const auto &from, const auto &to) {
                    if (from != stage) {
                        return os::rename_exclusive(from, to);
                    }

                    if (restored) {
                        std::filesystem::rename(backup, sdk);
                    }

                    if (change == "owner") {
                        write_private_json(marker, {{"token", "foreign"}});
                    } else if (change == "empty") {
                        ensure_private_directory(directory / "foreign");
                    } else {
                        const auto file = directory / recipe.front().target / "source.properties";
                        std::filesystem::rename(file, project / "original");
                        std::filesystem::copy_file(project / "original", file);
                    }

                    return false;
                });
            } catch (const VoyemuError &) {
                refused = true;
            }

            check(refused && std::filesystem::exists(journal), "changed SDK inventory accepted");
            const auto hash = sha256_file(journal);

            for (int retry = 0; retry < 2; ++retry) {
                refused = false;
                try {
                    install_native_dependencies(project, true, 0);
                } catch (const VoyemuError &) {
                    refused = true;
                }

                check(refused && sdk_replace::identity(directory) == old &&
                              std::filesystem::exists(sdk) == restored &&
                              sha256_file(journal) == hash &&
                              (change != "owner" ||
                               read_private_json(marker).at("token") == "foreign") &&
                              (change != "empty" ||
                               std::filesystem::is_empty(directory / "foreign")),
                      "retry reclaimed a changed SDK");
            }
        }
    }
}

static void replacement_checks(const std::filesystem::path &root) {
    const auto recipe = native_dependencies(native_dependency_host());

    for (const std::string mode : {"publish", "throw", "occupied", "rollback", "crash", "committed",
                                   "changed", "foreign-backup", "substituted", "cleanup"}) {
        const auto project = root / mode, parent = project / ".local/toolchains";
        const auto sdk = parent / "native-sdk", backup = parent / "native-sdk.previous";
        const auto journal = parent / "native-sdk.replace.json";
        const auto stage = project / "stage/.local/toolchains/native-sdk";
        installed_sdk_fixture(project, recipe);
        installed_sdk_fixture(project / "stage", recipe);
        const auto old = sdk_replace::identity(sdk), next = sdk_replace::identity(stage);

        if (mode == "crash" || mode == "committed" || mode == "cleanup") {
            interrupt_replacement(project);

            if (mode == "cleanup") {
                const auto remains = parent /
                                     read_private_json(parent / "cleanup.json").get<std::string>();
                const auto file = remains / recipe.front().target / "source.properties";
                const auto hash = sha256_file(file);
                check(!std::filesystem::exists(remains / "native-deps.json"),
                      "receipt not removed");
                check(install_native_dependencies(project, true, 0).at("cached") == true &&
                              sdk_replace::identity(sdk) == next && sha256_file(file) == hash &&
                              !std::filesystem::exists(backup) && !std::filesystem::exists(journal),
                      "cleanup interruption blocked retry or lost remnants");
                continue;
            }
        } else {
            os::FileLock lock(parent / "native-sdk.lock", true);
            check(lock.held(), "fixture lock unavailable");

            if (mode == "changed") {
                std::filesystem::rename(sdk, project / "original");
                installed_sdk_fixture(project, recipe);
            }

            if (mode == "foreign-backup") {
                ensure_private_directory(backup);
            }

            std::string failure;
            try {
                sdk_replace::publish(sdk, stage, old, [&](const auto &from, const auto &to) {
                    if (from == stage && mode == "throw") {
                        throw std::runtime_error("injected publish failure");
                    }

                    if (from == stage && mode == "occupied") {
                        ensure_private_directory(sdk);
                    }

                    if ((mode == "rollback" || mode == "substituted") && to == sdk) {
                        return false;
                    }

                    return os::rename_exclusive(from, to);
                });
            } catch (const std::exception &error) {
                failure = error.what();
            }

            if (mode == "publish") {
                check(failure.empty() && sdk_replace::identity(sdk) == next &&
                              !std::filesystem::exists(backup) && !std::filesystem::exists(journal),
                      "SDK publication failed");
                continue;
            }

            check(!failure.empty(), "injected SDK failure ignored");

            if (mode == "throw" || mode == "changed" || mode == "foreign-backup") {
                check(sdk_replace::identity(mode == "changed" ? project / "original" : sdk) ==
                                      old &&
                              std::filesystem::exists(sdk) && !std::filesystem::exists(journal) &&
                              (mode != "foreign-backup" || std::filesystem::is_empty(backup)) &&
                              (mode != "throw" || failure == "injected publish failure"),
                      "failed SDK replacement changed existing paths");
                continue;
            }

            check(failure.find(backup.string()) != std::string::npos, "missing backup diagnostic");
        }

        check(sdk_replace::identity(backup) == old && std::filesystem::exists(journal),
              "interrupted SDK replacement lost its backup");

        if (mode == "substituted") {
            std::filesystem::rename(backup, project / "original");
            std::filesystem::rename(stage, backup);
        }

        if (mode == "occupied" || mode == "substituted") {
            bool refused = false;
            try {
                install_native_dependencies(project, true, 0);
            } catch (const std::exception &error) {
                refused = std::string(error.what()).find(backup.string()) != std::string::npos;
            }

            check(refused && std::filesystem::exists(journal), "unsafe recovery accepted");

            if (mode == "occupied") {
                check(std::filesystem::is_empty(sdk) && sdk_replace::identity(backup) == old,
                      "occupied SDK overwritten");
                std::filesystem::rename(sdk, project / "foreign");
            } else {
                check(!std::filesystem::exists(sdk) && sdk_replace::identity(backup) == next,
                      "substitute backup restored");
                continue;
            }
        }

        check(install_native_dependencies(project, true, 0).at("cached") == true &&
                      sdk_replace::identity(sdk) == (mode == "committed" ? next : old) &&
                      !std::filesystem::exists(backup) && !std::filesystem::exists(journal),
              "retry did not recover the expected SDK");
    }
}

int main(int argc, char **argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--interrupt-sdk") {
            const auto project = std::filesystem::canonical(argv[2]);
            const auto parent = project / ".local/toolchains", sdk = parent / "native-sdk";
            const auto stage = project / "stage/.local/toolchains/native-sdk";
            os::FileLock lock(parent / "native-sdk.lock", true);
            check(lock.held(), "child lock unavailable");

            if (project.filename() == "cleanup") {
                sdk_replace::publish(sdk, stage, sdk_replace::identity(sdk),
                                     sdk_replace::move_exclusive,
                                     [](const std::filesystem::path &path) -> std::uintmax_t {
                                         write_private_json(path.parent_path() / "cleanup.json",
                                                            path.filename().string());
                                         check(std::filesystem::remove(path / "native-deps.json"),
                                               "cleanup failed");
                                         std::_Exit(42);
                                     });

                return 1;
            }

            sdk_replace::publish(
                    sdk, stage, sdk_replace::identity(sdk), [&](const auto &from, const auto &to) {
                        if (from == stage) {
                            if (project.filename() == "committed") {
                                check(os::rename_exclusive(from, to), "publish failed");
                            }

                            std::_Exit(42);
                        }

                        return os::rename_exclusive(from, to);
                    });

            return 1;
        }

        // Optional integration check against an installed official NDK. No downloads, copies,
        // locks or writes to the installed tree; generated fixtures never override product pins.
        if (argc == 3 && std::string_view(argv[1]) == "--sdk-with-separate-ndk") {
            const std::filesystem::path sdk(argv[2]);
            const auto host = native_dependency_host();
            const auto receipt = read_private_json(sdk / "native-deps.json", 8 << 20);
            const auto ndk = sdk / retired_native_dependencies(host).front().target;
            check(native_dependency_receipt_matches(receipt, host, native_dependencies(host)) &&
                          std::filesystem::is_directory(ndk),
                  "expected three SDK components and an installed NDK");
            const auto files = verified_native_sdk_files(sdk);
            check(files.is_array() && files.size() == receipt.at("files").get<std::size_t>() &&
                          sha256_bytes(files.dump()) ==
                                  receipt.at("tree_sha256").get<std::string>() &&
                          std::none_of(files.begin(), files.end(),
                                       [](const Json &item) {
                                           return item.at("path").get<std::string>().starts_with(
                                                   "ndk/");
                                       }),
                  "separate NDK changed the SDK inventory");
            std::cout << "verified separate upstream NDK and " << files.size() << " SDK files\n";

            return 0;
        }

        if (argc == 3 && std::string_view(argv[1]) == "--fresh-external-ndk") {
            const auto root = std::filesystem::canonical(argv[2]);
            check(!std::filesystem::exists(root / ".local"),
                  "fresh root must start without cache, SDK or archive");
            const auto selected = native_ndk_directory(root);
            const auto &spec = native_ndk_archive();
            const auto receipt = root / ".local/toolchains" /
                                 ("ndk-audit-" + spec.at("sha256").get<std::string>() + ".json");
            const auto audit = read_private_json(receipt, 8 << 20);
            check(sha256_bytes(audit.dump()) == spec.at("inventory_sha256").get<std::string>() &&
                          audit.at("archive_bytes") == spec.at("archive_bytes"),
                  "fresh NDK audit differs from pinned official inventory");
            check(!std::filesystem::exists(root / ".local/toolchains/downloads") &&
                          !std::filesystem::exists(root / ".local/toolchains/native-sdk"),
                  "fresh NDK lookup downloaded or installed SDK");
            std::cout << "fresh external NDK verified without ZIP, SDK or download: "
                      << selected.string() << '\n';

            return 0;
        }

        if (argc == 3 && std::string_view(argv[1]) == "--external-ndk") {
            std::cout << native_ndk_directory(std::filesystem::canonical(argv[2])).string() << '\n';

            return 0;
        }

        for (const auto *host : {"darwin/arm64", "darwin/x64", "win32/x64"}) {
            const auto components = native_dependencies(host);
            check(components.size() == 3 && retired_native_dependencies(host).size() == 2,
                  "three native SDK components, the NDK and CMake retired");
            check(native_runtime_dependencies(host).size() == 2,
                  "runtime only needs emulator and ADB components");
            std::set<std::string> targets;

            for (const auto &component : components) {
                check(targets.insert(component.target).second &&
                              component.pin.url.starts_with("https://") &&
                              component.pin.sha256.size() == 64 && !component.revision.empty(),
                      "exact unique pinned dependency");
                check(!component.target.starts_with("cmdline-tools") &&
                              !component.target.starts_with("platforms"),
                      "no Java SDK manager or compile SDK");

                for (const auto &binary : component.executables) {
                    check(!binary.ends_with(".bat") && !binary.ends_with(".jar") &&
                                  binary.find("python") == std::string::npos,
                          "native executables only");
                }
            }

            check(components.at(1).pin.sha256 ==
                          (std::string_view(host) == "darwin/arm64"
                                   ? "b88e9c3d624ea87689477a28c7c89c7d0310e8558e1e0a6eec2da4d100d14901"
                           : std::string_view(host) == "darwin/x64"
                                   ? "35c7706fc2292aad554c2bb9c2a6f47703af15f8444b11738919e41fd56fb716"
                                   : "bcd56a16b02fde514616282299d0e26d535b8304326f0358ff8ec5398e87eb40"),
                  "architecture-specific engine pin");
        }

        // Preparation runs e2fsck of the Emulator archive on macOS arm64 and Windows x64.
        for (const auto &[host, file] : {std::pair{"darwin/arm64", "emulator/bin64/e2fsck"},
                                         std::pair{"win32/x64", "emulator/bin64/e2fsck.exe"}}) {
            const auto pin = native_runtime_file_pin(host, file);
            check(pin.size() == 64 &&
                          pin.find_first_not_of("0123456789abcdef") == std::string::npos,
                  "pinned runtime file of the Emulator archive");
        }

        for (const auto &[host, file] :
             {std::pair{"darwin/x64", "emulator/bin64/e2fsck"},
              std::pair{"win32/x64", "emulator/bin64/e2fsck"}, std::pair{"linux", "emulator"}}) {
            bool missing = false;
            try {
                native_runtime_file_pin(host, file);
            } catch (const std::exception &e) {
                missing = std::string_view(e.what()).starts_with("DEPS_HOST:");
            }

            check(missing, "runtime file without a pin is rejected");
        }

        const auto recipes = native_dependencies(native_dependency_host());
        Json receipt = {{"schema", 1},
                        {"host", native_dependency_host()},
                        {"manifest_sha256", "unrelated toolchain metadata changed"},
                        {"components", Json::array()}};

        for (const auto &item : recipes) {
            receipt["components"].push_back({{"target", item.target},
                                             {"revision", item.revision},
                                             {"archive_sha256", item.pin.sha256}});
        }

        check(native_dependency_receipt_matches(receipt, native_dependency_host(), recipes),
              "unrelated manifest entries do not invalidate exact SDK recipes");
        auto rejects = [&](const Json &bad) {
            check(!native_dependency_receipt_matches(bad, native_dependency_host(), recipes),
                  "changed dependency identity accepted");
        };
        auto bad = receipt;
        bad["host"] = "foreign";
        rejects(bad);
        bad = receipt;
        bad["schema"] = 2;
        rejects(bad);

        for (std::size_t i = 0; i < recipes.size(); ++i) {
            for (const auto *key : {"target", "revision", "archive_sha256"}) {
                bad = receipt;
                bad["components"][i][key] = "changed";
                rejects(bad);
            }
        }

        bad = receipt;
        bad["components"].erase(0);
        rejects(bad);
        bad = receipt;
        bad["components"].push_back(bad["components"][0]);
        rejects(bad);
        bad = receipt;
        bad["components"][1] = bad["components"][0];
        rejects(bad);
        bool host = false;
        try {
            native_dependencies("freebsd/x64");
        } catch (...) {
            host = true;
        }

        check(host, "unsupported host cannot fall back");
        // This host installs its own archives and NDK binaries, never those of another host.
        const std::map<std::string_view, std::vector<std::string>> archive_names{
                {"darwin", {"darwin", "macosx"}}, {"linux", {"linux"}}, {"win32", {"win"}}};

        auto selected = native_dependencies(native_dependency_host());

        for (auto &component : retired_native_dependencies(native_dependency_host())) {
            selected.push_back(std::move(component));
        }

        for (const auto &component : selected) {
            const auto &names = archive_names.at(os::dependency_system);
            check(std::any_of(names.begin(), names.end(),
                              [&](const std::string &name) {
                                  return component.pin.url.find("/" + name) != std::string::npos ||
                                         component.pin.url.find("-" + name) != std::string::npos ||
                                         component.pin.url.find("_" + name) != std::string::npos;
                              }),
                  "archive of another host selected");
        }

        check(retired_native_dependencies(native_dependency_host())
                              .at(0)
                              .executables.at(0)
                              .starts_with("toolchains/llvm/prebuilt/" + std::string(os::ndk_host) +
                                           "/") &&
                      native_ndk_tool("clang").starts_with("toolchains/llvm/prebuilt/" +
                                                           std::string(os::ndk_host) + "/"),
              "NDK binaries of another host selected");
        const auto root = std::filesystem::temp_directory_path() /
                          ("voyemu-deps-" + random_token());
        ensure_private_directory(root);
        struct Cleanup {
            std::filesystem::path path;

            ~Cleanup() {
                std::filesystem::remove_all(path);
            }
        } cleanup{root};
        replacement_checks(root);
        changed_inventory_checks(root);
        pending_backup_checks(root);
        runtime_binding_checks(root);
        installed_metadata_checks(root);
        retired_component_checks(root);
        separate_ndk_checks(root);

        // Creating a symbolic link needs a privilege on Windows.
        if (!os::host_windows) {
            const auto ndk = root / "inventory-fixture";
            ensure_private_directory(ndk / "bin");
            auto put = [](const std::filesystem::path &p, const std::string &bytes) {
                std::ofstream(p, std::ios::binary) << bytes;
            };
            put(ndk / "bin/tool", "upstream");
            std::filesystem::create_symlink("tool", ndk / "bin/alias");
            put(ndk / "source.properties", "Pkg.Revision = 1\n");
            const auto expected = inspect_external_ndk_inventory(ndk, std::string(64, 'a'), 123);
            const auto pin = sha256_bytes(expected.dump());
            check(expected.at("files").size() == 3 && expected.at("archive_bytes") == 123,
                  "upstream format inventory differs");
            put(ndk / "bin/tool", "modified");
            check(sha256_bytes(
                          inspect_external_ndk_inventory(ndk, std::string(64, 'a'), 123).dump()) !=
                          pin,
                  "changed NDK bytes retained upstream pin");
            put(ndk / "bin/tool", "upstream");
            put(ndk / "extra", "bad");
            check(sha256_bytes(
                          inspect_external_ndk_inventory(ndk, std::string(64, 'a'), 123).dump()) !=
                          pin,
                  "extra NDK file retained upstream pin");
            std::filesystem::remove(ndk / "extra");
            std::filesystem::remove(ndk / "bin/alias");
            std::filesystem::create_symlink("../source.properties", ndk / "bin/alias");
            check(sha256_bytes(
                          inspect_external_ndk_inventory(ndk, std::string(64, 'a'), 123).dump()) !=
                          pin,
                  "changed alias retained upstream pin");
        }

        // Every supported host reuses an external NDK against its own archive inventory; Linux
        // installs the NDK from its pinned archive only.
        if (os::platform_name != "Linux") {
            const auto &archive = native_ndk_archive();
            check(archive.at("url").get<std::string>().ends_with(
                          os::host_windows ? "-windows.zip" : "-darwin.zip") &&
                          archive.contains("archive_bytes") && archive.contains("inventory_sha256"),
                  "host NDK archive inventory pin missing");
            const auto external = root / "external-ndk";
            ensure_private_directory(external);
            const char *previous = std::getenv("NDK_HOME");
            struct Restore {
                std::string value;

                ~Restore() {
                    set_environment("NDK_HOME", value);
                }
            } restore{previous ? previous : ""};
            set_environment("NDK_HOME", external.string());
            {
                std::ofstream out(external / "source.properties");
                out << "Pkg.Revision = 1.0.0\n";
            }
            bool wrong = false;
            try {
                native_ndk_directory(root);
            } catch (const std::exception &e) {
                wrong = std::string_view(e.what()).starts_with("DEPS_VERSION:");
            }

            check(wrong, "wrong external NDK revision accepted");
            {
                std::ofstream out(external / "source.properties");
                out << "Pkg.Revision = 29.0.14206865\n";
            }
            bool no_download = false;
            try {
                native_ndk_directory(root);
            } catch (const std::exception &e) {
                no_download = std::string_view(e.what()).starts_with("DEPS_NDK_AUDIT:");
            }

            check(no_download && !std::filesystem::exists(root / ".local/toolchains/downloads"),
                  "external NDK audit must not download");
        }

        bool offline = false;
        try {
            install_native_dependencies(root, true, 0);
        } catch (const std::exception &error) {
            offline = std::string_view(error.what()).starts_with("DOWNLOAD_OFFLINE:");
        }

        check(offline, "offline install cannot download missing payload");
        check(!std::filesystem::exists(root / ".local/toolchains/native-sdk") &&
                      os::FileLock(root / ".local/toolchains/native-sdk.lock", true).held(),
              "failed install publishes nothing and releases own lock");

        for (const auto &entry : std::filesystem::directory_iterator(root / ".local/work/tmp")) {
            check(!entry.path().filename().string().starts_with("native-sdk-"),
                  "failed install cleans owned staging");
        }

        if (argc == 2) {
            const auto installed = root / ("voyemu" + std::string(os::executable_suffix));
            ensure_private_directory(root / ".local/machines");
            std::filesystem::copy_file(std::filesystem::canonical(argv[1]), installed);
            ProcessSpec command;
            command.executable = installed;
            command.arguments = {"deps", "--offline"};
            command.directory = root;
            command.output = root / "deps.log";
            const auto reply = execute(command, 10000);
            check(reply.exit_code != 0 &&
                          reply.output.find("DOWNLOAD_OFFLINE") != std::string::npos,
                  "native CLI dispatches deps without legacy interpreter");
        }

        std::cout
                << "native dependency catalog, offline fail-closed and owned install cleanup passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

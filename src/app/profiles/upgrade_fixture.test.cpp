#include "upgrade_fixture.hpp"
#include "profile_runtime.hpp"
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace voyemu;
using voyemu::random_token;

constexpr std::string_view operation = "in-place system upgrade";

// The baseline age of a control entry: an old stamp proves that aging on its own is no
// modification.
constexpr auto aged = -std::chrono::hours(336);

void expect(bool ok, const char *message) {
    if (!ok) {
        std::cerr << message << '\n';
        throw std::runtime_error(message);
    }
}

void write(const fs::path &path, std::string_view content) {
    std::ofstream(path, std::ios::binary) << content;
}

// An exact reported kind: the token "bytes" never also matches an entry reported as
// "bytes-and-time".
bool reports_kind(const std::string &message, std::string_view kind) {
    return message.find(" kind=" + std::string(kind) + " ") != std::string::npos;
}

fs::path stage_machine(const fs::path &base, bool locks) {
    const auto seed = base / "seed", launch = base / "launch";

    fs::create_directories(seed / "android");
    fs::create_directories(launch / "active");
    write(seed / "runtime.json", "{\"seed\":true}");
    write(seed / "android" / "system.img", "system bytes");

    if (locks) {
        write(launch / "active" / "probe.launch.lock", "");
        write(launch / "active" / "probe.supervisor.lock", "");
    }

    return launch;
}

// A refused probe that also modifies the tree: exactly the behavior the strict refusal detects.
std::function<void()> modify_reusing(const std::function<void()> &modify) {
    return [modify] {
        modify();
        throw VoyemuError("ASSET_UNPUBLISHED", "probe refused the in-place system upgrade");
    };
}

// A refused probe that changes nothing.
const std::function<void()> &clean_refusal() {
    static const std::function<void()> refuse([] {
        throw VoyemuError("ASSET_UNPUBLISHED", "probe refused the in-place system upgrade");
    });

    return refuse;
}

// The diagnostic of a modified machine, caught for its checks.
std::string refused_modification(const fs::path &root, const std::function<void()> &modify,
                                 upgrade_fixture::RefusalCase probe,
                                 const fs::path &scope = "launch") {
    probe.profile = "probe";
    try {
        upgrade_fixture::expect_refusal(root / "seed", root / scope, operation,
                                        modify_reusing(modify), probe);
    } catch (const std::runtime_error &error) {
        const std::string message(error.what());

        expect(message.find("refused after modifying the machine") != std::string::npos,
               "expected a refusal after modification");

        return message;
    }

    throw std::runtime_error("modified machine refusal not reported");
}

bool carries_no_hex_digest(const std::string &message) {
    for (std::size_t index = 0; index + 64 <= message.size(); ++index) {
        bool digest = true;

        for (std::size_t offset = 0; digest && offset < 64; ++offset) {
            digest = std::isxdigit(static_cast<unsigned char>(message[index + offset])) != 0;
        }

        if (digest) {
            return false;
        }
    }

    return true;
}

void lock_checks(const fs::path &root, const std::string &selector) {
    const auto machine = machine_identity("probe", selector);
    const auto scoped = profile_launch_directory(root, "probe", machine);
    const auto active = native_current_active_directory(root, "probe", machine);
    const auto config = scoped.parent_path() / (machine.name + ".configuration.lock");

    fs::create_directories(root / "seed");
    fs::create_directories(active);
    write(root / "seed/probe.launch.lock", "");
    write(active / "other.supervisor.lock", "");
    write(scoped.parent_path() / "configuration.lock", "");
    write(scoped.parent_path() / "other.configuration.lock", "");
    write(scoped / "configuration.lock", "");
    const upgrade_fixture::RefusalCase probe{"probe-locks", selector.empty() ? "default" : "named",
                                             nullptr, "probe"};
    const auto clean = [&] {
        upgrade_fixture::expect_refusal(root / "seed", scoped, operation, clean_refusal(), probe);
    };
    clean();
    expect(!fs::exists(config), "observation created a lock");
    const auto change = [&](const fs::path &path, bool add, std::string_view expected) {
        const auto parent = path.parent_path();
        const auto stamp = fs::last_write_time(parent);
        const auto message = refused_modification(
                root,
                [&] {
                    if (add) {
                        write(path, "");
                    } else {
                        fs::remove(path);
                    }

                    fs::last_write_time(parent, stamp);
                },
                probe, scoped);
        expect(message.find(expected) != std::string::npos, "incorrect lock presence");
        expect(message.find(add ? "created=1; removed=0; changed=0"
                                : "created=0; removed=1; changed=0") != std::string::npos,
               "lock change not isolated");
    };
    change(config, true,
           "launch=absent/absent supervisor=absent/absent configuration=absent/present");
    clean();
    change(active / "probe.launch.lock", true,
           "launch=absent/present supervisor=absent/absent configuration=present/present");
    change(active / "probe.supervisor.lock", true,
           "launch=present/present supervisor=absent/present");
    change(config, false, "configuration=present/absent");
    change(active / "probe.launch.lock", false, "launch=present/absent supervisor=present/present");
    change(active / "probe.supervisor.lock", false,
           "supervisor=present/absent configuration=absent/absent");
    clean();
    expect(!fs::exists(config), "observation restored a removed lock");
}

void collection_failure(const fs::path &root, bool before, bool configuration) {
    const auto scoped = stage_machine(root, false);
    bool called = false;
    const auto invalidate = [&] {
        if (configuration) {
            fs::create_directory(root / "launch.configuration.lock");
        } else {
            fs::remove_all(root / "seed");
        }
    };

    if (before) {
        invalidate();
    }

    try {
        upgrade_fixture::expect_refusal(root / "seed", scoped, operation, modify_reusing([&] {
                                            called = true;
                                            invalidate();
                                        }));
    } catch (const std::runtime_error &error) {
        const std::string message(error.what());
        expect(called != before &&
                       message.find(before ? "stage=before" : "stage=after") != std::string::npos,
               "wrong snapshot stage");
        expect(message.find(configuration ? "role=publication-configuration-lock"
                                          : "role=tree-root") != std::string::npos,
               "wrong snapshot role");
        expect(message.find("code=") != std::string::npos &&
                       message.find(root.string()) == std::string::npos &&
                       message.find("private-token") == std::string::npos &&
                       carries_no_hex_digest(message),
               "unsafe snapshot failure");

        return;
    }

    throw std::runtime_error("unreadable snapshot accepted");
}
} // namespace

int main() {
    fs::path base;

    try {
        base = fs::canonical(fs::temp_directory_path()) / ("upgrade-fixture-" + random_token());
        fs::create_directory(base);

        // Controls: a refusal that changes nothing passes without and with lock roles, and aging
        // both a file and a directory before the snapshot is no modification. A clean refusal also
        // never creates the production configuration lock.
        for (const bool locks : {false, true}) {
            const auto root = base / (locks ? "baseline-locked" : "baseline-unlocked");
            const auto launch = stage_machine(root, locks);

            fs::last_write_time(root / "seed" / "android" / "system.img",
                                fs::file_time_type::clock::now() + aged);
            fs::last_write_time(root / "seed" / "android", fs::file_time_type::clock::now() + aged);
            upgrade_fixture::expect_refusal(root / "seed", launch, operation, clean_refusal(),
                                            {"probe-clean", locks ? "locked" : "unlocked"});
            expect(!fs::exists(root / "launch.configuration.lock"),
                   "clean refusal created the configuration lock");
        }

        {
            // A probe that succeeds accepts unpublished assets.
            const auto root = base / "accepted";

            fs::create_directories(root);
            stage_machine(root, false);

            try {
                upgrade_fixture::expect_refusal(root / "seed", root / "launch", operation, [] {},
                                                {"probe-accepted", "unlocked"});
                expect(false, "accepted probe reported nothing");
            } catch (const std::runtime_error &error) {
                const std::string message(error.what());

                expect(message.find("accepted unpublished assets") != std::string::npos,
                       "unexpected accept report");
            }
        }
        {
            // A refusal by another exact code is rethrown: the fixture checks the reason, not any
            // refusal in flight.
            const auto root = base / "other-reason";

            fs::create_directories(root);
            stage_machine(root, false);

            try {
                upgrade_fixture::expect_refusal(root / "seed", root / "launch", operation,
                                                [] {
                                                    throw VoyemuError(
                                                            "PORTABLE_RUNTIME",
                                                            "system upgrade manifest CAS differs");
                                                },
                                                {"probe-other-reason", "unlocked"});
                expect(false, "other code accepted as unpublished refusal");
            } catch (const VoyemuError &error) {
                expect(error.code() == "PORTABLE_RUNTIME",
                       "other code not rethrown by its exact reason");
            }
        }
        {
            // Byte changes stay detected when the time is restored: an exact kind, so a report of
            // "bytes-and-time" can never satisfy the bytes check.
            const auto root = base / "restored-bytes";

            fs::create_directories(root);
            stage_machine(root, true);
            const auto changed = root / "seed" / "android" / "system.img";
            const auto kept = fs::last_write_time(changed);
            int verify_source = 0;
            const auto message =
                    refused_modification(root,
                                         [&] {
                                             write(changed, "system edits");
                                             fs::last_write_time(changed, kept);
                                         },
                                         {"probe-restored-bytes", "locked", &verify_source});

            expect(reports_kind(message, "bytes"), "restored bytes not reported as bytes");
            expect(!reports_kind(message, "bytes-and-time"),
                   "restored bytes also reported as bytes-and-time");
            expect(message.find("case=probe-restored-bytes/locked") != std::string::npos,
                   "case label missing");
            expect(message.find("changed=file kind=bytes time-ticks=0 queried-ticks=0 ") !=
                           std::string::npos,
                   "byte-only change lost a timestamp");
            expect(message.find("locks launch=present/present supervisor=present/present") !=
                           std::string::npos,
                   "per-side lock presence missing");
            expect(message.find(" configuration=absent/absent") != std::string::npos,
                   "configuration presence missing");
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing");
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest");
        }
        {
            // A simultaneous byte and time change is reported as its own kind, and the exact
            // bytes check never accepts it.
            const auto root = base / "changed-bytes-and-time";

            fs::create_directories(root);
            stage_machine(root, false);
            const auto changed = root / "seed" / "runtime.json";
            int verify_source = 0;
            const auto message = refused_modification(
                    root,
                    [&] {
                        write(changed, "{\"seed\":false}");
                        fs::last_write_time(changed, fs::file_time_type::clock::now() + aged);
                    },
                    {"probe-bytes-and-time", "unlocked", &verify_source});

            expect(reports_kind(message, "bytes-and-time"),
                   "simultaneous change not reported as bytes-and-time");
            expect(!reports_kind(message, "bytes"),
                   "bytes-and-time entry satisfied the exact bytes check");
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest");
        }
        {
            // The path set alone must catch changes even with the parent time restored.
            const auto root = base / "path-only";
            stage_machine(root, false);
            const auto directory = root / "seed/android";
            const auto stamp = fs::last_write_time(directory);

            for (const bool add : {true, false}) {
                const auto message = refused_modification(
                        root,
                        [&] {
                            if (add) {
                                write(directory / "private-token", "private-content");
                            } else {
                                fs::remove(directory / "private-token");
                            }

                            fs::last_write_time(directory, stamp);
                        },
                        {"probe-path", "unlocked"});
                expect(message.find(add ? "created=1; removed=0; changed=0"
                                        : "created=0; removed=1; changed=0") != std::string::npos,
                       "path change not isolated");
                expect(message.find("private-") == std::string::npos &&
                               message.find(root.string()) == std::string::npos &&
                               carries_no_hex_digest(message),
                       "unsafe path diagnostic");
            }
        }
        {
            // A pure time change of a file and a directory stays detected.
            const auto root = base / "touched";

            fs::create_directories(root);
            stage_machine(root, false);
            int verify_source = 0;
            const auto message = refused_modification(
                    root,
                    [&] {
                        fs::last_write_time(root / "seed" / "runtime.json",
                                            fs::file_time_type::clock::now() + aged);
                        fs::last_write_time(root / "seed" / "android",
                                            fs::file_time_type::clock::now() + aged);
                    },
                    {"probe-touched", "unlocked", &verify_source});

            expect(message.find("directory kind=time") != std::string::npos,
                   "directory touch not reported");
            expect(message.find("file kind=time") != std::string::npos, "file touch not reported");
            expect(message.find("time-ticks=") != std::string::npos,
                   "enumeration interval missing");
            expect(message.find("queried-ticks=") != std::string::npos,
                   "path query interval missing");
            expect(message.find("observed=consistent/consistent") != std::string::npos,
                   "observation method missing");
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing");
        }
        {
            // Added and removed entries stay detected, including creating a lock role during the
            // refusal: the locks are then reported per side.
            const auto root = base / "added-removed";

            fs::create_directories(root);
            stage_machine(root, false);
            int verify_source = 0;
            const auto message = refused_modification(
                    root,
                    [&] {
                        write(root / "launch" / "active" / "probe.launch.lock", "");
                        fs::remove(root / "seed" / "android" / "system.img");
                    },
                    {"probe-added-removed", "unlocked", &verify_source});

            expect(message.find("created=1") != std::string::npos, "added entry not reported");
            expect(message.find("profile-launch-lock") != std::string::npos,
                   "lock role not reported");
            expect(message.find("removed=1") != std::string::npos, "removed entry not reported");
            expect(message.find("locks launch=absent/present") != std::string::npos,
                   "per-side lock presence missing");
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing");
        }
        {
            // Staging with full rollback inside a directory aged before the snapshot stays
            // detected through the directory time: a temporary publication followed by a
            // rollback is still a modification, and the aged baseline alone is not.
            const auto root = base / "staged";

            fs::create_directories(root);
            stage_machine(root, false);
            const auto directory = root / "seed" / "android";

            fs::last_write_time(directory, fs::file_time_type::clock::now() + aged);
            const auto message = refused_modification(root,
                                                      [&] {
                                                          write(directory / "staged.img",
                                                                "temporary bytes");
                                                          fs::remove(directory / "staged.img");
                                                      },
                                                      {"probe-staged", "unlocked"});

            expect(message.find("created=0; removed=0; changed=1 ") != std::string::npos,
                   "staged rollback changed another entry count");
            expect(reports_kind(message, "time"), "staged rollback not reported");
            expect(message.find("directory kind=time") != std::string::npos,
                   "aged directory time not reported");
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest");
        }
        {
            // Five changed entries keep the fifth visible behind an explicit more marker: the
            // files exist before the snapshot and only their times move.
            const auto root = base / "summarized";

            fs::create_directories(root);
            stage_machine(root, false);

            for (const auto *name : {"one", "two", "three", "four", "five"}) {
                write(root / "seed" / "android" / name, name);
            }

            const auto message = refused_modification(
                    root,
                    [&] {
                        for (const auto *name : {"one", "two", "three", "four", "five"}) {
                            fs::last_write_time(root / "seed" / "android" / name,
                                                fs::file_time_type::clock::now() + aged);
                        }
                    },
                    {"probe-summarized", "unlocked"});

            expect(message.find("changed=5") != std::string::npos, "change count missing");
            expect(message.find(" changed=more") != std::string::npos,
                   "hidden entries carry no more marker");
        }
        {
            // The reported diagnostics carry no raw names, digests or contents.
            const auto root = base / "hygiene";

            fs::create_directories(root);
            stage_machine(root, true);
            const auto message = refused_modification(root,
                                                      [&] {
                                                          write(root / "seed" / "runtime.json",
                                                                "{\"seed\":false}");
                                                      },
                                                      {"probe-hygiene", "locked"});

            expect(message.find("runtime.json") == std::string::npos,
                   "diagnostic quotes a path name");
            expect(message.find("system.img") == std::string::npos,
                   "diagnostic quotes a path name");
            expect(message.find("probe.launch.lock") == std::string::npos,
                   "diagnostic quotes a path name");
            expect(message.find("probe.supervisor.lock") == std::string::npos,
                   "diagnostic quotes a path name");
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest");
        }
        {
            // Both time observations of one snapshot agree on an untouched local tree, so a
            // reported divergence distinguishes the observation method from a real change.
            const auto root = base / "observed";

            fs::create_directories(root);
            stage_machine(root, true);
            const auto message = refused_modification(
                    root,
                    [&] {
                        fs::last_write_time(root / "seed" / "android",
                                            fs::file_time_type::clock::now() + aged);
                    },
                    {"probe-observed", "locked"});

            expect(message.find("directory kind=time") != std::string::npos,
                   "aged directory time not reported");
            expect(message.find("observed=consistent/consistent") != std::string::npos,
                   "observation method missing");
            expect(message.find("time-ticks=") != std::string::npos,
                   "enumeration interval missing");
            expect(message.find("queried-ticks=") != std::string::npos,
                   "path query interval missing");
            expect(message.find("role=") == std::string::npos, "unexpected role field");
        }
        lock_checks(base / "named", "current");
        lock_checks(base / "default", "");

        for (const bool before : {true, false}) {
            const auto root = base / (before ? "private-token-before" : "private-token-after");
            collection_failure(root / "missing", before, false);
            collection_failure(root / "invalid-lock", before, true);
        }

        {
            const auto root = base / "root-time";
            stage_machine(root, false);
            const auto message = refused_modification(
                    root,
                    [&] {
                        fs::last_write_time(root / "seed", fs::file_time_type::clock::now() + aged);
                    },
                    {"probe-root", "unlocked"});
            expect(message.find("observed=path-only/path-only") != std::string::npos &&
                           message.find(" time-ticks=") == std::string::npos,
                   "root reported as enumerated");
        }
        {
            // Model disagreement on either side independently of the host's directory cache.
            const upgrade_fixture::LockPaths locks(base / "launch", "probe");
            const auto now = fs::file_time_type::clock::now();
            const upgrade_fixture::Snapshot same{{"entry", {now, now, ""}}};
            const upgrade_fixture::Snapshot different{{"entry", {now + aged, now, ""}}};
            expect(upgrade_fixture::describe_refusal({}, same, different, locks)
                                   .find("observed=consistent/diverging") != std::string::npos,
                   "after disagreement not identified");
            expect(upgrade_fixture::describe_refusal({}, different, same, locks)
                                   .find("observed=diverging/consistent") != std::string::npos,
                   "before disagreement not identified");
        }
        upgrade_fixture::published_only(false);
    } catch (const std::exception &) {
        std::cerr << "upgrade_fixture FAIL\n";
        std::error_code ignored;
        fs::remove_all(base, ignored);

        return 1;
    }

    std::error_code ignored;
    fs::remove_all(base, ignored);
    std::cout << "upgrade_fixture PASS\n";

    return 0;
}

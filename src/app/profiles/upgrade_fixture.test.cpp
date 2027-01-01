#include "upgrade_fixture.hpp"
#include "profile_runtime.hpp"
#include <cctype>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace voyemu;
using voyemu::random_token;

constexpr std::string_view operation = "in-place system upgrade";

// The baseline age of a control entry: an old stamp proves that aging on its own is no
// modification.
constexpr auto aged = -std::chrono::hours(336);

struct CheckFailed final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void expect(bool ok, const char *message) {
    if (!ok) {
        throw CheckFailed(message);
    }
}

// Only the fixture's own diagnostics use static labels and sanitized snapshot summaries.
// Filesystem and operation exceptions can include arbitrary paths and contents.
void report_failure(std::ostream &output, std::string_view label, std::string_view step,
                    const std::exception_ptr &failure) {
    output << "upgrade_fixture FAIL; case=" << label;

    if (!step.empty()) {
        output << "; step=" << step;
    }

    output << "; ";
    try {
        std::rethrow_exception(failure);
    } catch (const CheckFailed &error) {
        output << error.what();
    } catch (const upgrade_fixture::SnapshotError &error) {
        output << error.what();
    } catch (const upgrade_fixture::MachineChanged &error) {
        output << error.what();
    } catch (const std::system_error &error) {
        output << "system error; code=" << error.code().value();
    } catch (const VoyemuError &) {
        output << "unexpected VoyemuError";
    } catch (...) {
        output << "unexpected exception";
    }
}

void write(const fs::path &path, std::string_view content) {
    std::ofstream stream(path, std::ios::binary);

    expect(stream.is_open(), "fixture open failed");
    stream << content;
    stream.close();
    expect(stream.good(), "fixture write or close failed");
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
    } catch (const upgrade_fixture::MachineChanged &error) {
        expect(std::string_view(error.what()).find("refused after modifying the machine") !=
                       std::string_view::npos,
               "expected a refusal after modification");

        return error.what();
    }

    throw CheckFailed("modified machine refusal not reported");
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

void lock_checks(const fs::path &root, const std::string &selector, std::string_view &step) {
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
    const auto clean = [&](std::string_view phase) {
        step = phase;
        upgrade_fixture::expect_refusal(root / "seed", scoped, operation, clean_refusal(), probe);
    };
    clean("initial");
    expect(!fs::exists(config), "observation created a lock");
    const auto change = [&](std::string_view phase, const fs::path &path, bool add,
                            std::string_view expected) {
        step = phase;
        const auto parent = path.parent_path();
        const auto stamp = fs::last_write_time(parent);
        const auto message = refused_modification(
                root,
                [&] {
                    if (add) {
                        write(path, "");
                    } else {
                        expect(fs::remove(path), "fixture removal found no entry");
                    }

                    fs::last_write_time(parent, stamp);
                },
                probe, scoped);
        expect(message.find(expected) != std::string::npos, "incorrect lock presence");
        expect(message.find(add ? "created=1; removed=0; changed=0"
                                : "created=0; removed=1; changed=0") != std::string::npos,
               "lock change not isolated");
    };
    change("add-configuration", config, true,
           "launch=absent/absent supervisor=absent/absent configuration=absent/present");
    clean("with-configuration");
    change("add-launch", active / "probe.launch.lock", true,
           "launch=absent/present supervisor=absent/absent configuration=present/present");
    change("add-supervisor", active / "probe.supervisor.lock", true,
           "launch=present/present supervisor=absent/present");
    change("remove-configuration", config, false, "configuration=present/absent");
    change("remove-launch", active / "probe.launch.lock", false,
           "launch=present/absent supervisor=present/present");
    change("remove-supervisor", active / "probe.supervisor.lock", false,
           "supervisor=present/absent configuration=absent/absent");
    clean("final");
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
    } catch (const upgrade_fixture::SnapshotError &error) {
        std::ostringstream report;
        report_failure(report, "collection", {}, std::current_exception());
        const auto message = report.str();
        expect(message.ends_with(error.what()), "snapshot diagnostic lost");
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

    throw CheckFailed("unreadable snapshot accepted");
}
} // namespace

int main() {
    fs::path base;
    std::string_view label = "setup", step;
    const auto start = [&](std::string_view name) {
        label = name;
        step = {};

        return base / name;
    };

    try {
        const auto candidate = fs::canonical(fs::temp_directory_path()) /
                               ("upgrade-fixture-" + random_token());
        expect(fs::create_directory(candidate), "fixture directory already exists");
        base = candidate;

        // Controls: a refusal that changes nothing passes without and with lock roles, and aging
        // both a file and a directory before the snapshot is no modification. A clean refusal also
        // never creates the production configuration lock.
        for (const bool locks : {false, true}) {
            const auto root = start(locks ? "baseline-locked" : "baseline-unlocked");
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
            const auto root = start("accepted");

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
            const auto root = start("other-reason");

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
            const auto root = start("restored-bytes");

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
            const auto root = start("changed-bytes-and-time");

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
            const auto root = start("path-only");
            stage_machine(root, false);
            const auto directory = root / "seed/android";
            const auto stamp = fs::last_write_time(directory);

            for (const bool add : {true, false}) {
                step = add ? "add" : "remove";
                const auto message = refused_modification(
                        root,
                        [&] {
                            if (add) {
                                write(directory / "private-token", "private-content");
                            } else {
                                expect(fs::remove(directory / "private-token"),
                                       "fixture removal found no entry");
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
            const auto root = start("touched");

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
            const auto root = start("added-removed");

            fs::create_directories(root);
            stage_machine(root, false);
            int verify_source = 0;
            const auto message = refused_modification(
                    root,
                    [&] {
                        write(root / "launch" / "active" / "probe.launch.lock", "");
                        expect(fs::remove(root / "seed" / "android" / "system.img"),
                               "fixture removal found no entry");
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
            const auto root = start("staged");

            fs::create_directories(root);
            stage_machine(root, false);
            const auto directory = root / "seed" / "android";

            fs::last_write_time(directory, fs::file_time_type::clock::now() + aged);
            const auto message =
                    refused_modification(root,
                                         [&] {
                                             write(directory / "staged.img", "temporary bytes");
                                             expect(fs::remove(directory / "staged.img"),
                                                    "fixture removal found no entry");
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
            const auto root = start("summarized");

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
            const auto root = start("hygiene");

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
            const auto root = start("observed");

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
        lock_checks(start("named"), "current", step);
        lock_checks(start("default"), "", step);

        for (const bool before : {true, false}) {
            const auto root = start(before ? "collection-before" : "collection-after") /
                              "private-token";
            step = "missing";
            collection_failure(root / "missing", before, false);
            step = "invalid-lock";
            collection_failure(root / "invalid-lock", before, true);
        }

        {
            const auto root = start("root-time");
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
            const upgrade_fixture::LockPaths locks(start("disagreement"), "probe");
            const auto now = fs::file_time_type::clock::now();
            const auto unchanged = [&](upgrade_fixture::EntryState before,
                                       upgrade_fixture::EntryState after) {
                return upgrade_fixture::describe_refusal({}, {{"entry", before}},
                                                         {{"entry", after}}, locks)
                        .empty();
            };
            const upgrade_fixture::EntryState stale{now + aged, now, "", true};
            const upgrade_fixture::EntryState current{now, now, "", true};
            expect(unchanged(stale, current), "directory enumeration caught up with path time");
            expect(!unchanged(current, stale), "new enumeration discrepancy was ignored");
            expect(!unchanged(stale, {now, now + aged, "", true}),
                   "changed path time hidden by stale enumeration");
            expect(!unchanged(stale, {now, now, "", false}), "directory replaced by file");
            expect(!unchanged({now + aged, now, "abc"}, {now, now, "abc"}),
                   "file enumeration change was ignored");
            const upgrade_fixture::Snapshot same{{"entry", {now, now, ""}}};
            const upgrade_fixture::Snapshot different{{"entry", {now + aged, now, ""}}};
            expect(upgrade_fixture::describe_refusal({}, same, different, locks)
                                   .find("observed=consistent/diverging") != std::string::npos,
                   "after disagreement not identified");
            expect(upgrade_fixture::describe_refusal({}, different, same, locks)
                                   .find("observed=diverging/consistent") != std::string::npos,
                   "before disagreement not identified");
        }
        {
            const auto root = start("diagnostics");
            stage_machine(root, false);
            const auto failure = [&](std::string_view phase, const std::function<void()> &call) {
                step = phase;
                try {
                    call();
                } catch (...) {
                    std::ostringstream report;
                    report_failure(report, label, step, std::current_exception());

                    return report.str();
                }

                throw CheckFailed("expected fixture failure was not reported");
            };
            const auto missing = root / "missing" / "private-token";
            expect(failure("write",
                           [&] {
                               write(missing, "private-content");
                           }) ==
                           "upgrade_fixture FAIL; case=diagnostics; step=write; fixture open failed",
                   "failed write not identified");
            const auto code = std::make_error_code(std::errc::permission_denied);
            expect(failure("filesystem",
                           [&] {
                               throw fs::filesystem_error("private-content", missing, code);
                           }) ==
                           "upgrade_fixture FAIL; case=diagnostics; step=filesystem; system error; code=" +
                                   std::to_string(code.value()),
                   "unsafe filesystem diagnostic");
            int calls = 0;
            const auto forged = failure("callback", [&] {
                refused_modification(
                        root,
                        [&] {
                            ++calls;
                            throw std::runtime_error(
                                    "private-token refused after modifying the machine");
                        },
                        {"probe-callback", "unlocked"});
            });
            expect(calls == 1 &&
                           forged ==
                                   "upgrade_fixture FAIL; case=diagnostics; step=callback; unexpected exception",
                   "callback error mistaken for a snapshot difference");
            expect(failure("unchanged",
                           [&] {
                               refused_modification(root, [] {}, {"probe-unchanged", "unlocked"});
                           })
                           .ends_with("step=unchanged; modified machine refusal not reported"),
                   "undetected change not distinguished from a callback failure");
            const auto changed = failure("unexpected-change", [&] {
                upgrade_fixture::expect_refusal(
                        root / "seed", root / "launch", operation, modify_reusing([&] {
                            write(root / "seed/private-token", "private-content");
                        }),
                        {"probe-diagnostic", "unlocked"});
            });
            expect(changed.find("case=probe-diagnostic/unlocked; created=1;") !=
                                   std::string::npos &&
                           changed.find("private-") == std::string::npos &&
                           changed.find(root.string()) == std::string::npos &&
                           carries_no_hex_digest(changed),
                   "unsafe or missing snapshot difference");
        }
        label = "reset";
        step = {};
        upgrade_fixture::published_only(false);
    } catch (...) {
        report_failure(std::cerr, label, step, std::current_exception());
        std::cerr << '\n';
        std::error_code ignored;
        fs::remove_all(base, ignored);

        return 1;
    }

    std::error_code ignored;
    fs::remove_all(base, ignored);
    std::cout << "upgrade_fixture PASS\n";

    return 0;
}

#include "upgrade_fixture.hpp"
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

void expect(bool ok, const std::string &message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

void write(const fs::path &path, std::string_view content) {
    std::ofstream(path, std::ios::binary) << content;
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
                                 upgrade_fixture::RefusalCase probe) {
    try {
        upgrade_fixture::expect_refusal(root / "seed", root / "launch", operation,
                                        modify_reusing(modify), probe);
    } catch (const std::runtime_error &error) {
        const std::string message(error.what());

        expect(message.find("refused after modifying the machine") != std::string::npos,
               "expected a refusal after modification, got: " + message);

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
} // namespace

int main() {
    fs::path base;

    try {
        base = fs::canonical(fs::temp_directory_path()) / ("upgrade-fixture-" + random_token());
        fs::create_directory(base);

        // Controls: a refusal that changes nothing passes without and with lock roles, and aging
        // the entries before the refusal is no modification.
        for (const bool locks : {false, true}) {
            const auto root = base / (locks ? "baseline-locked" : "baseline-unlocked");
            const auto launch = stage_machine(root, locks);

            fs::last_write_time(root / "seed" / "android" / "system.img",
                                fs::file_time_type::clock::now() + aged);
            upgrade_fixture::expect_refusal(root / "seed", launch, operation, clean_refusal(),
                                            {"probe-clean", locks ? "locked" : "unlocked"});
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
                       "unexpected accept report: " + message);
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
            // Byte changes stay detected when the time is restored.
            const auto root = base / "restored-bytes";

            fs::create_directories(root);
            stage_machine(root, true);
            const auto changed = root / "seed" / "android" / "system.img";
            const auto kept = fs::last_write_time(changed);
            int verify_source = 0;
            const auto message =
                    refused_modification(root,
                                         [&] {
                                             write(changed, "different bytes");
                                             fs::last_write_time(changed, kept);
                                         },
                                         {"probe-restored-bytes", "locked", &verify_source});

            expect(message.find("kind=bytes") != std::string::npos,
                   "restored bytes not reported as bytes: " + message);
            expect(message.find("case=probe-restored-bytes/locked") != std::string::npos,
                   "case label missing: " + message);
            expect(message.find("baseline=stable") != std::string::npos,
                   "baseline stability missing: " + message);
            expect(message.find("locks launch=present supervisor=present") != std::string::npos,
                   "lock presence missing: " + message);
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing: " + message);
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest: " + message);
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
                   "directory touch not reported: " + message);
            expect(message.find("file kind=time") != std::string::npos,
                   "file touch not reported: " + message);
            expect(message.find("time-ticks=") != std::string::npos,
                   "enumeration interval missing: " + message);
            expect(message.find("queried-ticks=") != std::string::npos,
                   "path query interval missing: " + message);
            expect(message.find("observed=") != std::string::npos,
                   "observation method missing: " + message);
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing: " + message);
        }
        {
            // Added and removed entries stay detected, including creating a lock role during the
            // refusal.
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

            expect(message.find("created=1") != std::string::npos,
                   "added entry not reported: " + message);
            expect(message.find("profile-launch-lock") != std::string::npos,
                   "lock role not reported: " + message);
            expect(message.find("removed=1") != std::string::npos,
                   "removed entry not reported: " + message);
            expect(message.find("locks launch=present") != std::string::npos,
                   "lock presence missing: " + message);
            expect(message.find("verify_source=0") != std::string::npos,
                   "verify_source count missing: " + message);
        }
        {
            // Staging with full rollback inside an aged directory stays detected through the
            // directory time: a temporary publication followed by a rollback is still a
            // modification.
            const auto root = base / "staged";

            fs::create_directories(root);
            stage_machine(root, false);
            const auto directory = root / "seed" / "android";
            const auto message = refused_modification(
                    root,
                    [&] {
                        fs::last_write_time(directory, fs::file_time_type::clock::now() + aged);
                        write(directory / "staged.img", "temporary bytes");
                        fs::remove(directory / "staged.img");
                    },
                    {"probe-staged", "unlocked"});

            expect(message.find("kind=time") != std::string::npos,
                   "staged rollback not reported: " + message);
            expect(message.find("directory kind=time") != std::string::npos,
                   "aged directory time not reported: " + message);
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest: " + message);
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
                   "diagnostic quotes a path name: " + message);
            expect(message.find("system.img") == std::string::npos,
                   "diagnostic quotes a path name: " + message);
            expect(message.find("probe.launch.lock") == std::string::npos,
                   "diagnostic quotes a path name: " + message);
            expect(message.find("probe.supervisor.lock") == std::string::npos,
                   "diagnostic quotes a path name: " + message);
            expect(carries_no_hex_digest(message), "diagnostic quotes a digest: " + message);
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
                   "aged directory time not reported: " + message);
            expect(message.find("observed=consistent") != std::string::npos,
                   "observation method missing: " + message);
            expect(message.find("time-ticks=") != std::string::npos,
                   "enumeration interval missing: " + message);
            expect(message.find("queried-ticks=") != std::string::npos,
                   "path query interval missing: " + message);
            expect(message.find("role=") == std::string::npos, "unexpected role field: " + message);
        }

        upgrade_fixture::published_only(false);
    } catch (const std::exception &error) {
        std::cerr << "upgrade_fixture FAIL: " << error.what() << '\n';
        std::error_code ignored;
        fs::remove_all(base, ignored);

        return 1;
    }

    std::error_code ignored;
    fs::remove_all(base, ignored);
    std::cout << "upgrade_fixture PASS\n";

    return 0;
}

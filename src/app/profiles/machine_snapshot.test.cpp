#include "machine_snapshot.hpp"
#include "os/state_file.hpp"
#include "portable_runtime_internal.hpp"
#include "scratch_directory.hpp"
#include <iostream>
namespace fs = std::filesystem;
using namespace voyemu;
// A simulated process death must escape the transaction’s std::exception rollback path.
struct Crash {};
enum class Stop {
    none,
    before,
    after,
    android,
    qnx,
    manifest,
    copy,
    committed,
    collision,
    write_error,
    owner
};
Stop stop;
fs::path interrupted;

void check(bool ok, std::string what) {
    if (!ok) {
        throw std::runtime_error(what);
    }
}

void put(const fs::path &path, const std::string &bytes) {
    std::ofstream file(path, std::ios::binary);

    file << bytes;
    file.close();
    check(bool(file), "write " + path.string());
}

namespace voyemu {
namespace os {
bool fixture_rename(const fs::path &from, const fs::path &to) {
    if (to.extension() == ".snapshot" && (stop == Stop::before || stop == Stop::after)) {
        interrupted = from;

        if (stop == Stop::after) {
            check(rename_exclusive(from, to), "publish rename");
        }

        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }

    if (stop == Stop::collision && to.extension() == ".snapshot") {
        check(fs::create_directory(to), "fixture collision");
        put(to / "foreign", "private");
    }

    return rename_exclusive(from, to);
}
} // namespace os

void fixture_bytes(const fs::path &to, const std::string &text) {
    if ((stop == Stop::android && to.filename() == "new-.voyemu-cold-android") ||
        (stop == Stop::qnx && to.filename() == "new-.voyemu-cold-qnx")) {
        interrupted = to.string() + ".pending";
        put(interrupted, text.substr(0, 19));
        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }

    if (stop == Stop::write_error) {
        put(to.string() + ".pending", text.substr(0, 11));
        throw std::runtime_error("synthetic write failure");
    }

    write_private_json_bytes(to, text);
}

void fixture_json(const fs::path &to, const Json &json, size_t maximum = 32768) {
    if (to.filename() == "manifest.json" && stop == Stop::manifest) {
        interrupted = to.string() + ".pending";
        put(interrupted, json.dump().substr(0, 23));
        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }

    if (to.filename() == ".owner.json" && stop == Stop::owner) {
        interrupted = to.string() + ".pending";
        put(interrupted, json.dump().substr(0, 20));
        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }

    write_private_json(to, json, maximum);

    if (stop == Stop::committed && to.filename() == ".voyemu-restore.json" &&
        json.at("phase") == "committed") {
        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }
}

namespace portable_detail {
void fixture_copy(const fs::path &source, const std::string &sha, const fs::path &to,
                  uint64_t reserve, const fs::path &alias = {}) {
    if (stop == Stop::copy) {
        interrupted = to;
        put(to, "a");
        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
    }

    copy_sparse(source, sha, to, reserve, alias);
}
} // namespace portable_detail
} // namespace voyemu
#define rename_exclusive fixture_rename
#define write_private_json_bytes fixture_bytes
#define write_private_json fixture_json
#define copy_sparse fixture_copy
// NOLINTNEXTLINE(bugprone-suspicious-include): inject file faults only in this test binary.
#include "machine_snapshot.cpp"
#undef copy_sparse
#undef write_private_json
#undef write_private_json_bytes
#undef rename_exclusive

// Only interrupt file operations in this test binary. Recovery runs in an unmodified CLI.
using Tree = std::map<fs::path, std::string>;

static Tree tree(const fs::path &root) {
    Tree state;

    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        const auto &file = entry.path();
        state[file] = entry.is_symlink() ? "link:" + fs::read_symlink(file).string()
                      : entry.is_directory()
                              ? "directory"
                              : sha256_file(file) + ":" + std::to_string(fs::file_size(file)) +
                                        ":" + std::to_string(fs::hard_link_count(file));
    }

    return state;
}

struct Fixture {
    fs::path root;
    MachineIdentity machine;
    fs::path seed = root / "machines" / machine.name, data = seed / "android",
             scope = native_machine_directory(root, machine.profile, machine),
             cache = scope / "android/cache.img", user = data / "userdata-qemu.img.qcow2",
             snaps = root / ".local/machines/.snapshots" / machine.name,
             set = snaps / "base.snapshot", journal = seed / ".voyemu-restore.json";
    std::string overlay;

    explicit Fixture(const fs::path &installation,
                     const std::string &name = "trial-" + random_token())
        : root(installation), machine(machine_identity("synthetic", name)) {
        ensure_private_directory(data);
        ensure_private_directory(scope / "active");
        ensure_private_directory(cache.parent_path());
        ensure_private_directory(snaps);
        const auto pin = sha256_bytes("fixture");
        const Json clean{{"receipt_sha256", pin},
                         {"boot_files", {{"kernel-ranchu", pin}}},
                         {"files", {{"fixture", pin}}},
                         {"images", {{"system.img", pin}}}};
        write_private_json(
                seed / "profile.json",
                {{"id", machine.profile},
                 {"android",
                  {{"package", "system-images;android-28;default;arm64-v8a"},
                   {"revision", "1"},
                   {"url", "https://dl.google.com/android/repository/sys-img/android/fixture.zip"},
                   {"sha256", pin},
                   {"clean_base", clean}}}});
        Json android{{"api", 28}, {"abi", "arm64-v8a"}, {"base_archive_sha256", pin}};
        auto image = [&](Json &group, const std::string &relative) {
            const auto file = seed / relative;
            group["images"][file.filename().string()] = {{"file", relative},
                                                         {"bytes", fs::file_size(file)},
                                                         {"sha256", sha256_file(file)}};
        };

        for (std::string role : portable_detail::android_names) {
            put(data / role, "abcdefgh");
            image(android, "android/" + role);
        }

        // Only the two magic bytes occupy a data block in the immutable sparse cache.
        const auto base_cache = data / "cache.img";
        std::string header(1080, '\0');
        put(base_cache, header + "\x53\xef");
        fs::resize_file(base_cache, 69206016);
        image(android, "android/cache.img");
        Json qnx{{"guest_arch", "aarch64"}};
        const auto adapter = std::ranges::find(qnx_adapter_registry, QnxGuestPlatform::qinggan09,
                                               &QnxAdapterSpec::platform);
        check(adapter != qnx_adapter_registry.end(), "missing test layout");
        const auto layout = qnx_runtime_layout(adapter->name);
        qnx_runtime_metadata(qnx, layout);
        ensure_private_directory(seed / "qnx");

        for (const auto &name : layout.images) {
            put(seed / "qnx" / name, name);
            image(qnx, "qnx/" + name);
        }

        write_private_json(seed / "runtime.json",
                           {{"schema", 1},
                            {"kind", "portable-guest-runtime"},
                            {"profile", machine.profile},
                            {"profile_sha256", sha256_file(seed / "profile.json")},
                            {"android", android},
                            {"qnx", qnx}});
        write_private_json(scope / "activation.json", {{"schema", 1},
                                                       {"kind", "runtime-configuration"},
                                                       {"profile", machine.profile},
                                                       {"machine", machine.name},
                                                       {"seed", seed.string()}});
        overlay = std::string("QFI\xfb\0\0\0\3", 8) + std::string(16, '\0');
        layers();
        // Let the CLI create both lock pairs before taking any inventory.
        command("restore", "missing", 4, "MACHINE_SNAPSHOT:");
    }

    void layers() const {
        for (std::string role : portable_detail::android_names) {
            put(data / (role + ".qcow2"), overlay + "a");
        }

        put(cache, "oldcache");
    }

    Tree state() const {
        auto result = tree(seed);
        result.merge(tree(scope));
        result.merge(tree(snaps));

        return result;
    }

    void command(std::string action, std::string name, int exit, std::string_view reason) const {
        ProcessSpec spec;
        spec.executable = root / "voyemu";
        spec.arguments = {"--lang=en", "machine", action, seed.string(), "--name", name};
        spec.directory = root;
        const auto result = execute(spec, 30000);
        check(!result.timed_out && result.exit_code == exit &&
                      result.output.find(reason) != std::string::npos,
              action + " " + name + ": " + result.output);
    }

    void save() const {
        command("snapshot", "base", 0, "Saved snapshot base");
        put(user, overlay + "b");
        put(cache, "newcache");
    }

    void interrupt(Stop when, bool restore) const {
        stop = when;
        interrupted.clear();
        try {
            const StoppedMachineLock stopped(seed);
            machine_snapshot(root, machine, seed, "base", restore);
        } catch (Crash) {
            stop = Stop::none;

            return;
        }

        throw std::runtime_error("interruption point not reached");
    }

    void sweep(const Tree &expected, bool blocked = false, std::string name = "missing") const {
        for (int i = 0; i < 2; ++i) {
            command("restore", name, 4, blocked ? "MACHINE_RESTORE_UNKNOWN:" : "MACHINE_SNAPSHOT:");
            check(state() == expected, "recovery changed unexpected paths or bytes");
        }

        // Public errors are redacted; also check why the operation stopped.
        const StoppedMachineLock stopped(seed);
        try {
            machine_snapshot(root, machine, seed, name, true);
            throw std::logic_error("unexpected restore");
        } catch (const VoyemuError &error) {
            const std::string_view diagnostic = error.what();
            check(blocked ? diagnostic.starts_with(
                                    "MACHINE_RESTORE_UNKNOWN: recovery not completed:")
                          : diagnostic == "MACHINE_SNAPSHOT: named snapshot does not exist",
                  error.what());
        }

        check(state() == expected, "retry changed recovery state");
    }

    void restored() const {
        check(sha256_file(user) == sha256_bytes(overlay + "a") &&
                      sha256_file(cache) == sha256_bytes("oldcache"),
              "wrong published generation");
        require_machine_restore_complete(seed);

        for (const auto guest : {MachineGuest::android, MachineGuest::qnx}) {
            check(machine_restore_cold(seed, guest), "missing cold marker");
            consume_machine_restore_cold(seed, guest);
            check(!machine_restore_cold(seed, guest), "cold marker not consumed");
        }
    }
};

int main(int argc, char **argv) try {
    check(argc == 2, "CLI path required");
    ScratchDirectory installation("snapshot-recovery");
    const auto &root = installation.path();
    ensure_private_directory(root / ".local/machines");
    fs::copy_file(argv[1], root / "voyemu");
    {
        Fixture f(root, "snapshots");
        check(!valid_profile_name(".snapshots"), "snapshot store is a valid machine name");
        const auto unrelated = f.scope / "snapshots/base.snapshot";
        ensure_private_directory(unrelated);
        put(unrelated / "keep", "user data");
        const auto before = tree(unrelated);
        f.save();
        f.command("restore", "base", 0, "Restored snapshot base");
        f.restored();
        check(tree(unrelated) == before, "snapshot command changed the machine namespace");
    }
    auto test = [&](const std::string &name, auto body) {
        Fixture f(root);
        try {
            body(f);
            std::cout << "PASS " << name << std::endl;
        } catch (const std::exception &e) {
            throw std::runtime_error(name + ": " + e.what());
        }
    };

    for (auto [when, label] : {std::pair{Stop::android, "android"}, std::pair{Stop::qnx, "qnx"}}) {
        test(std::string("partial-cold-") + label, [&](const Fixture &f) {
            f.save();
            const auto before = f.state();
            f.interrupt(when, true);
            check(fs::file_size(interrupted) == 19, "marker prefix missing");
            f.sweep(before);
            f.command("restore", "base", 0, "Restored snapshot base");
            f.restored();
        });
    }

    for (auto [when, label] :
         {std::pair{Stop::before, "before"}, std::pair{Stop::after, "after"},
          std::pair{Stop::copy, "copy"}, std::pair{Stop::manifest, "manifest"}}) {
        test(std::string("save-") + label, [&](const Fixture &f) {
            auto before = f.state();
            f.interrupt(when, false);
            const auto stage = (when == Stop::copy || when == Stop::manifest)
                                       ? interrupted.parent_path().parent_path()
                                       : interrupted.parent_path();
            check(fs::exists(stage / ".owner.json") && fs::exists(f.set) == (when == Stop::after),
                  "publication boundary");

            if (when == Stop::after) {
                before[f.set] = "directory";
                before.merge(tree(f.set));
            }

            f.sweep(before);

            if (when != Stop::after) {
                f.command("snapshot", "base", 0, "Saved snapshot base");
            }

            check(!fs::exists(f.set / ".owner.json") &&
                          sha256_file(f.set / f.user.filename()) == sha256_file(f.user),
                  "incorrect publication");
        });
    }

    test("foreign-portable", [](const Fixture &f) {
        const auto stage = f.snaps / (".pending-" + random_token());
        ensure_private_directory(stage);
        write_private_json(stage / ".owner.json",
                           {{"kind", "portable-runtime"}, {"token", random_token()}});
        put(stage / "userdata-qemu.img", "partial copy");
        f.sweep(f.state());
    });

    for (const std::string kind :
         {"extra", "owner-link", "owner-partial", "other-token", "other-machine", "other-runtime",
          "wrong-size", "same-size", "payload-extra", "hardlink", "symlink", "manifest-extra",
          "manifest-pending"}) {
        test("save-preserve-" + kind, [&](const Fixture &f) {
            const bool link = kind == "hardlink" || kind == "symlink";
            f.interrupt(link ? Stop::copy : Stop::before, false);
            const auto payload = link ? interrupted.parent_path() : interrupted;
            const auto stage = payload.parent_path(), marker = stage / ".owner.json";
            auto owner = read_private_json(marker);

            if (kind == "extra") {
                put(stage / "foreign", "private");
            } else if (kind == "owner-link") {
                fs::create_hard_link(marker, f.seed / "linked-owner");
            } else if (kind == "owner-partial") {
                put(marker, "{");
            } else if (kind == "other-token") {
                owner["token"] = random_token();
                write_private_json(marker, owner);
            } else if (kind == "other-machine") {
                owner["machine"] = "another";
                write_private_json(marker, owner);
            } else if (kind == "other-runtime") {
                owner["manifest"]["runtime_sha256"] = sha256_bytes("another");
                write_private_json(marker, owner);
            } else if (kind == "wrong-size" || kind == "same-size") {
                put(payload / "cache.img", kind == "wrong-size" ? "much too large" : "foreign!");
            } else if (kind == "payload-extra") {
                put(payload / "foreign", "user-data");
            } else if (link) {
                const auto peer = f.seed / "peer";
                put(peer, "abcdefgh");
                const auto destination = payload / "userdata-qemu.img";

                if (kind == "hardlink") {
                    fs::create_hard_link(peer, destination);
                } else {
                    fs::create_symlink(peer, destination);
                }
            } else if (kind == "manifest-extra") {
                put(payload / "manifest.json", "{}");
            } else {
                put(payload / "manifest.json.pending", "{");
            }

            f.sweep(f.state());
        });
    }

    for (const std::string kind :
         {"other-pending", "disk-pending", "foreign-prefix", "symlink", "hardlink", "directory",
          "owner", "extra", "old-file", "duplicate", "same-size"}) {
        test("restore-preserve-" + kind, [&](const Fixture &f) {
            f.save();
            f.interrupt(Stop::android, true);
            const auto stage = interrupted.parent_path(),
                       other = stage / "new-.voyemu-cold-qnx.pending",
                       disks = f.data / stage.filename();

            if (kind == "other-pending") {
                put(stage / "other.pending", "keep");
            } else if (kind == "disk-pending") {
                put(disks / "new-userdata-qemu.img.pending", "keep");
            } else if (kind == "foreign-prefix") {
                put(interrupted, "{foreign");
            } else if (kind == "symlink" || kind == "hardlink") {
                const auto peer = f.seed / "peer";
                put(peer, "{");

                if (kind == "hardlink") {
                    fs::create_hard_link(peer, other);
                } else {
                    fs::create_symlink(peer, other);
                }
            } else if (kind == "directory") {
                fs::create_directory(other);
            } else if (kind == "owner") {
                auto identity = read_private_json(f.journal);
                identity.erase("phase");
                const auto owner = disks / (".owner-" + sha256_bytes(identity.dump()));
                check(fs::is_regular_file(owner) && fs::file_size(owner) == 0,
                      "wrong owner before mutation");
                put(owner, "owner changed");
            } else if (kind == "extra") {
                put(disks / "extra", "keep");
            } else if (kind == "old-file") {
                put(disks / "old-userdata-qemu.img", "changed!");
            } else if (kind == "duplicate") {
                put(stage / "new-.voyemu-cold-android", "keep");
            } else {
                put(disks / "new-userdata-qemu.img", "foreign!");
            }

            f.sweep(f.state(), true);
        });
    }

    for (const std::string kind : {"pending-size-0", "pending-size-1", "pending-size-2",
                                   "initial-cold", "initial-wrong-flag"}) {
        test(kind, [&](const Fixture &f) {
            const bool initial = kind.starts_with("initial-");

            if (initial) {
                // The target has no overlays or bound cache. The live machine has both.
                for (std::string role : portable_detail::android_names) {
                    fs::remove(f.data / (role + ".qcow2"));
                }

                fs::remove(f.cache);
                f.command("snapshot", "base", 0, "Saved snapshot base");
                f.layers();
            } else {
                f.save();
            }

            const auto before = f.state();
            f.interrupt(initial ? Stop::qnx : Stop::android, true);
            const auto journal = read_private_json(f.journal);
            const auto marker = [&](bool flag) {
                return Json{{"schema", 1},
                            {"android_initial", flag},
                            {"restore", journal.at("token")}}
                               .dump() +
                       "\n";
            };
            const auto text = marker(initial);
            check(journal.at("after").at("userdata-qemu.img.qcow2").is_null() == initial &&
                          !journal.at("before").at("userdata-qemu.img.qcow2").is_null() &&
                          sha256_file(interrupted) == sha256_bytes(text.substr(0, 19)),
                  "wrong initial state or pending prefix");

            for (const auto *role : {"android-cold", "qnx-cold"}) {
                const auto &descriptor = journal.at("after").at(role);
                check(descriptor.at("bytes") == text.size() &&
                              descriptor.at("sha256") == sha256_bytes(text),
                      "cold descriptor differs");
            }

            const bool wrong = kind == "initial-wrong-flag";
            put(interrupted, kind == "pending-size-0" ? "" : marker(initial && !wrong));

            if (kind == "pending-size-2") {
                put(interrupted.parent_path() / "new-.voyemu-cold-qnx.pending", text.substr(0, 17));
            }

            f.sweep(wrong ? f.state() : before, wrong);
        });
    }

    test("restore-partial-copy", [](const Fixture &f) {
        f.save();
        const auto before = f.state();
        f.interrupt(Stop::copy, true);
        check(fs::file_size(interrupted) == 1, "partial disk not staged");
        f.sweep(before);
    });
    test("published-survives-retry", [](const Fixture &f) {
        auto expected = f.state();
        f.interrupt(Stop::after, false);
        expected[f.set] = "directory";
        expected.merge(tree(f.set));

        for (int i = 0; i < 2; ++i) {
            f.command("snapshot", "base", 4, "MACHINE_SNAPSHOT:");
            // The CLI intentionally hides internal diagnostics. Verify the precise reason too.
            try {
                const StoppedMachineLock stopped(f.seed);
                machine_snapshot(f.root, f.machine, f.seed, "base", false);
                throw std::logic_error("duplicate save accepted");
            } catch (const VoyemuError &e) {
                check(std::string(e.what()).ends_with("named snapshot already exists"), e.what());
            }

            check(f.state() == expected, "published snapshot changed on retry");
        }

        f.command("restore", "base", 0, "Restored snapshot base");
        f.restored();
    });

    for (bool tamper : {false, true}) {
        test(tamper ? "swapping-preserve" : "swapping-rollback", [&](const Fixture &f) {
            f.save();
            const auto before = f.state();
            try {
                const StoppedMachineLock stopped(f.seed);
                machine_snapshot(f.root, f.machine, f.seed, "base", true, {}, [&] {
                    if (sha256_file(f.cache) == sha256_bytes("oldcache") &&
                        sha256_file(f.user) == sha256_bytes(f.overlay + "b")) {
                        throw Crash{}; // NOLINT(bugprone-std-exception-baseclass)
                    }
                });
                throw std::logic_error("missed partial swap");
            } catch (Crash) {
                check(fs::is_regular_file(f.journal), "partial swap journal missing");
            }

            const auto journal = read_private_json(f.journal);
            check(journal.at("phase") == "swapping", "swap journal missing");

            if (tamper) {
                put(f.seed / (".voyemu-restore-" + journal.at("token").get<std::string>()) /
                            "extra",
                    "keep");
                f.sweep(f.state(), true, "base");
            } else {
                f.command("restore", "base", 4, "Rolled back an interrupted restore");
                check(f.state() == before, "partial swap not rolled back");
                f.sweep(before);
            }
        });
    }

    test("owner-write-incomplete", [](const Fixture &f) {
        f.interrupt(Stop::owner, false);
        const auto prefix = tree(interrupted.parent_path());
        f.sweep(f.state());
        f.command("snapshot", "base", 0, "Saved snapshot base");
        check(prefix == tree(interrupted.parent_path()), "incomplete owner was trusted");
    });
    test("collision", [](const Fixture &f) {
        auto before = f.state();
        stop = Stop::collision;
        try {
            const StoppedMachineLock stopped(f.seed);
            machine_snapshot(f.root, f.machine, f.seed, "base", false);
            throw std::logic_error("collision accepted");
        } catch (const VoyemuError &e) {
            check(e.code() == "MACHINE_SNAPSHOT" &&
                          std::string(e.what()).ends_with("publication failed"),
                  e.what());
        }

        stop = Stop::none;
        check(sha256_file(f.set / "foreign") == sha256_bytes("private"), "collision overwritten");
        before[f.set] = "directory";
        before.merge(tree(f.set));
        check(f.state() == before, "collision left staging");
        f.sweep(before);
    });
    test("cancelled-write", [](const Fixture &f) {
        f.save();
        const auto before = f.state();
        stop = Stop::write_error;
        try {
            const StoppedMachineLock stopped(f.seed);
            machine_snapshot(f.root, f.machine, f.seed, "base", true);
            throw std::logic_error("write failure lost");
        } catch (const VoyemuError &e) {
            check(e.code() == "MACHINE_RESTORE" &&
                          std::string(e.what()).ends_with("synthetic write failure"),
                  e.what());
        }

        stop = Stop::none;
        check(f.state() == before, "failed write not cancelled");
        f.sweep(before);
    });

    for (bool tamper : {false, true}) {
        test(tamper ? "committed-preserve" : "committed-recovery", [&](const Fixture &f) {
            auto expected = f.state();
            f.save();
            expected[f.set] = "directory";
            expected.merge(tree(f.set));
            f.interrupt(Stop::committed, true);
            const auto journal = read_private_json(f.journal);
            check(journal.at("phase") == "committed" &&
                          sha256_file(f.cache) == sha256_bytes("oldcache") &&
                          sha256_file(f.user) == sha256_bytes(f.overlay + "a"),
                  "not committed");

            if (tamper) {
                put(f.data / (".voyemu-restore-" + journal.at("token").get<std::string>()) /
                            "old-userdata-qemu.img",
                    "foreign!");
                f.sweep(f.state(), true, "base");
            } else {
                f.command("restore", "base", 0, "Restored snapshot base");
                f.restored();
                check(f.state() == expected, "committed generation changed");
                f.sweep(expected);
            }
        });
    }

    installation.cleanup();

    return 0;
} catch (Crash) {
    std::cerr << "unexpected snapshot interruption\n";

    return 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

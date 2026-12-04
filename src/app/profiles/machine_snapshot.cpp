#include "machine_snapshot.hpp"
#include "portable_runtime_internal.hpp"
#include "version.hpp"

namespace voyemu {
namespace {
namespace fs = std::filesystem;
using portable_detail::ordinary;
constexpr Check valid{"MACHINE_SNAPSHOT"};
constexpr std::uint64_t max_disk = 8ULL << 30, reserve = 64ULL << 20;
constexpr std::size_t max_record = 32768;

fs::path journal_path(const fs::path &seed) {
    return seed / ".voyemu-restore.json";
}

fs::path cold_path(const fs::path &seed, MachineGuest guest) {
    return seed / (guest == MachineGuest::android ? ".voyemu-cold-android" : ".voyemu-cold-qnx");
}

bool present(const fs::path &path) {
    return fs::exists(fs::symlink_status(path));
}

void sync_dir(const fs::path &path) {
    valid(os::sync_directory(path), "directory sync failed");
}

void rename_synced(const fs::path &from, const fs::path &to) {
    valid(os::rename_exclusive(from, to), "exclusive restore rename failed");
    sync_dir(to.parent_path());

    if (from.parent_path() != to.parent_path()) {
        sync_dir(from.parent_path());
    }
}

struct Disk {
    fs::path file, alias, backing;
    bool optional = false;
    std::uint64_t extent = 0;
    // The file belongs to the runtime state of one installation, not to the machine directory.
    bool installation = false;
};
using Disks = std::map<std::string, Disk>;

// Paths come from fixed roles, not from a snapshot or recovery record.
Disks machine_disks(const fs::path &seed, const fs::path &content, const Json &manifest) {
    const auto &android = manifest.at("android");
    const auto api = android.at("api").get<unsigned>();

    valid(api == 28 || api == 30, "unsupported Android disk layout");
    const auto &images = android.at("images");
    const auto data = seed / "android";
    Disks disks;

    for (const auto *partition :
         {"system.img", "vendor.img", "userdata-qemu.img", "encryptionkey.img"}) {
        const std::string role(partition);
        const auto &image = images.at(role);
        const auto relative = role == "system.img" ? portable_system_image_file(image, api)
                                                   : "android/" + role;
        valid(image.at("file") == relative, "unexpected Android image path");
        const auto backing = seed / relative;
        const auto overlay = role + ".qcow2";
        const auto alias = [&](const std::string &name) {
            return os::host_windows ? content / name : fs::path{};
        };
        disks.emplace(overlay, Disk{backing.parent_path() / overlay,
                                    role == "system.img" || role == "vendor.img" ? alias(overlay)
                                                                                 : fs::path{},
                                    backing, true});

        if (role == "userdata-qemu.img" || role == "encryptionkey.img") {
            disks.emplace(role, Disk{data / role,
                                     role == "encryptionkey.img" ? alias(role) : fs::path{},
                                     {},
                                     false,
                                     image.at("bytes").get<std::uint64_t>()});
        }
    }

    disks.emplace("cache.img", Disk{content / "cache.img", {}, {}, true, 0, true});
    disks.emplace("cache.img.qcow2",
                  Disk{content / "cache.img.qcow2", {}, content / "cache.img", true, 0, true});
    const auto &qnx = manifest.at("qnx");

    if (qnx.contains("persistence")) {
        for (const auto &role : {std::pair{"sysla-gpt-ramdisk-v3.img", 1025ULL << 20},
                                 std::pair{"userdata-qnx6.img", 32ULL << 20}}) {
            const auto &image = qnx.at("images").at(role.first);
            const auto relative = fs::path("qnx") / role.first;
            valid(image.at("file") == relative.generic_string() && image.at("bytes") == role.second,
                  "unexpected QNX persistent disk layout");
            disks.emplace(role.first, Disk{seed / relative, {}, {}, false, role.second});
        }
    }

    return disks;
}

// A QCOW backing name must resolve to the declared partition at the destination. The
// Android SDK can persist an absolute name; a snapshot with one is not relocatable.
void verify_overlay(const fs::path &file, const Disk &disk) {
    if (disk.backing.empty()) {
        return;
    }

    std::ifstream input(file, std::ios::binary);
    std::array<unsigned char, 24> header{};
    input.read(reinterpret_cast<char *>(header.data()), header.size());
    valid(bool(input) && header[0] == 'Q' && header[1] == 'F' && header[2] == 'I' &&
                  header[3] == 0xfb && header[4] == 0 && header[5] == 0 && header[6] == 0 &&
                  (header[7] == 2 || header[7] == 3),
          "QCOW2 disk header differs");
    std::uint64_t offset = 0;
    std::uint32_t length = 0;

    for (unsigned i = 8; i < 16; ++i) {
        offset = (offset << 8) | header[i];
    }

    for (unsigned i = 16; i < 20; ++i) {
        length = (length << 8) | header[i];
    }

    if (!length) {
        valid(!offset, "invalid QCOW2 backing extent");

        return;
    }

    valid(length <= 4096 && offset >= 24 && offset <= 65536, "invalid QCOW2 backing extent");
    std::string backing(length, '\0');
    input.seekg(static_cast<std::streamoff>(offset));
    input.read(backing.data(), length);
    valid(bool(input) &&
                  (backing == disk.backing.filename().string() ||
                   backing == disk.backing.string() || backing == disk.backing.generic_string()),
          "QCOW2 backing differs from selected machine");
}

Json describe_file(const fs::path &path, std::uintmax_t links = 1) {
    ordinary(path);
    const auto stamp = cache_file_identity(path, links);
    const auto size = fs::file_size(path);
    valid(size > 0 && size <= max_disk, "disk extent outside snapshot bounds");
    auto sha = sha256_file(path);
    valid(cache_file_identity(path, links) == stamp, "file changed during snapshot inspection");

    return {{"bytes", size}, {"sha256", std::move(sha)}};
}

bool known_alias(const Disk &disk) {
    if (disk.alias.empty() || !present(disk.alias) || fs::is_symlink(disk.alias)) {
        return false;
    }

    ordinary(disk.alias);
    valid(present(disk.file) && fs::equivalent(disk.file, disk.alias),
          "AVD hard link does not match the selected disk; start then stop the machine to rebind it");

    return true;
}

Json inventory(const Disks &disks) {
    auto files = Json::object();

    for (const auto &[role, disk] : disks) {
        if (!present(disk.file)) {
            valid(disk.optional, "required guest disk missing");
            files[role] = nullptr;
            continue;
        }

        const auto links = known_alias(disk) ? 2 : 1;
        files[role] = describe_file(disk.file, links);
        valid(!disk.extent || files.at(role).at("bytes") == disk.extent,
              "guest disk extent differs");
        verify_overlay(disk.file, disk);
    }

    return files;
}

struct Change {
    fs::path file;
    Json before, after;
    std::uintmax_t links = 1;

    fs::path stage(const std::string &token) const {
        return file.parent_path() / (".voyemu-restore-" + token);
    }

    fs::path old_file(const std::string &token) const {
        return stage(token) / ("old-" + file.filename().string());
    }

    fs::path new_file(const std::string &token) const {
        return stage(token) / ("new-" + file.filename().string());
    }
};
using Changes = std::vector<Change>;

void verify_descriptor(const Json &value) {
    valid(value.is_object() && value.size() == 2 && value.at("bytes").is_number_unsigned() &&
                  value.at("bytes") > 0 && value.at("bytes") <= max_disk &&
                  sha256_text(value.at("sha256").get<std::string>()),
          "invalid file descriptor");
}

// Without the installation files, as in a copy of the machine directory in another
// installation, a change covers only the machine's own files, which have no hard-linked aliases.
Changes changes_for(const Disks &disks, const fs::path &seed, const Json &before, const Json &after,
                    const Json &aliases, bool installation = true) {
    valid(before.is_object() && after.is_object() && aliases.is_object() &&
                  before.size() == disks.size() + 2 && after.size() == disks.size() + 2,
          "restore inventory differs");
    Changes result;
    std::size_t alias_count = 0;

    for (const auto &[role, disk] : disks) {
        const bool linked = aliases.contains(role);
        const auto &old = before.at(role), &next = after.at(role);
        valid(!linked || (!disk.alias.empty() && aliases.at(role) == true && !old.is_null()),
              "invalid alias entry");
        valid((!old.is_null() && !next.is_null()) || disk.optional, "required disk omitted");

        if (linked) {
            ++alias_count;
        }

        if (!installation && disk.installation) {
            continue;
        }

        if (linked && installation) {
            result.push_back({disk.alias, old, nullptr, 2});
        }

        result.push_back({disk.file, old, next, linked && installation ? 2u : 1u});
    }

    valid(aliases.size() == alias_count, "unknown alias entry");

    for (const auto &[key, guest] : {std::pair{"android-cold", MachineGuest::android},
                                     std::pair{"qnx-cold", MachineGuest::qnx}}) {
        result.push_back({cold_path(seed, guest), before.at(key), after.at(key)});
    }

    for (const auto &change : result) {
        for (const auto &descriptor : {change.before, change.after}) {
            if (!descriptor.is_null()) {
                verify_descriptor(descriptor);
            }
        }
    }

    return result;
}

// Backup and staged names are in an owned subdirectory beside each live file (same volume).
// A backup exists iff the original was moved. Undo in reverse, validating both generations.
// Keep new files under their staged names on rollback so an interruption can resume the undo.
void rollback(const Changes &changes, const std::string &token) {
    for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
        const auto &change = *it;
        const auto backup = change.old_file(token), staged = change.new_file(token);

        if (present(backup)) {
            valid(!change.before.is_null() && describe_file(backup, change.links) == change.before,
                  "restore backup differs");

            if (present(change.file)) {
                valid(!present(staged) && !change.after.is_null() &&
                              describe_file(change.file) == change.after,
                      "published file differs");
                rename_synced(change.file, staged);
            }

            rename_synced(backup, change.file);
        } else if (change.before.is_null()) {
            if (present(change.file)) {
                valid(!present(staged) && !change.after.is_null() &&
                              describe_file(change.file) == change.after,
                      "published file differs");
                rename_synced(change.file, staged);
            }
        } else {
            valid(describe_file(change.file, change.links) == change.before,
                  "original file differs");
        }
    }
}

void remove_staging(const Changes &changes, const std::string &token,
                    const std::set<fs::path> *owned = nullptr) {
    std::set<fs::path> directories;

    for (const auto &change : changes) {
        if ((owned && !owned->contains(change.stage(token))) || !present(change.stage(token))) {
            continue;
        }

        ordinary(change.stage(token));
        directories.insert(change.stage(token));

        for (const auto &file : {change.old_file(token), change.new_file(token)}) {
            if (present(file)) {
                ordinary(file);
                valid(fs::is_regular_file(file) && fs::remove(file),
                      "restore staging cleanup failed");
            }
        }
    }

    for (const auto &directory : directories) {
        valid(fs::remove(directory), "restore staging cleanup failed");
        sync_dir(directory.parent_path());
    }
}

void write_journal(const fs::path &path, const Json &journal) {
    write_private_json(path, journal, max_record);
    sync_dir(path.parent_path());
}

std::string finish_transaction(const fs::path &path, Json journal, const Changes &changes) {
    const auto token = journal.at("token").get<std::string>();
    auto phase = journal.at("phase").get<std::string>();

    valid(hex_text(token, 32) && (phase == "staging" || phase == "swapping" ||
                                  phase == "committed" || phase == "rolled_back"),
          "unknown restore journal state");

    // A staging restore has not touched a live file; its staging is all there is to undo.
    if (phase == "staging") {
        phase = "rolled_back";
    } else if (phase == "swapping") {
        rollback(changes, token);
        phase = "rolled_back";
        journal["phase"] = phase;
        write_journal(path, journal);
    }

    remove_staging(changes, token);
    valid(fs::remove(path), "restore journal cleanup failed");
    sync_dir(path.parent_path());

    return phase;
}

Json load_set(const fs::path &set, const Disks &disks, const std::string &name,
              const std::string &identity) {
    valid(present(set), "named snapshot does not exist");
    ordinary(set);
    ordinary(set / "manifest.json");
    const auto manifest = read_private_json(set / "manifest.json", max_record);
    valid(manifest.at("schema") == 1 && manifest.at("kind") == "voyemu-machine-snapshot" &&
                  manifest.at("name") == name && manifest.at("runtime_sha256") == identity,
          "snapshot name, format or machine preparation differs");
    const auto files = manifest.at("files");
    valid(files.is_object() && files.size() == disks.size(), "snapshot inventory differs");
    std::size_t count = 1;

    for (const auto &[role, disk] : disks) {
        const auto &descriptor = files.at(role);
        const auto file = set / role;

        if (descriptor.is_null()) {
            valid(disk.optional && !present(file), "missing or unexpected snapshot payload");
            continue;
        }

        ++count;
        verify_descriptor(descriptor);
        valid((!disk.extent || descriptor.at("bytes") == disk.extent) &&
                      describe_file(file) == descriptor,
              "snapshot disk size or SHA-256 differs");
        verify_overlay(file, disk);
    }

    for (const auto &entry : fs::directory_iterator(set)) {
        const auto name = entry.path().filename().string();
        valid(count > 0 && (name == "manifest.json" ||
                            (files.contains(name) && !files.at(name).is_null())),
              "unexpected snapshot file");
        --count;
    }

    valid(count == 0, "snapshot inventory differs");

    return files;
}

void save_set(const fs::path &set, const Disks &disks, const Json &files, const std::string &name,
              const std::string &identity) {
    valid(!present(set), "named snapshot already exists");
    ensure_private_directory(set.parent_path());
    ordinary(set.parent_path());
    auto stage =
            portable_detail::owned_directory(set.parent_path() / (".pending-" + random_token()));

    for (const auto &[role, disk] : disks) {
        if (!files.at(role).is_null()) {
            portable_detail::copy_sparse(disk.file, files.at(role).at("sha256").get<std::string>(),
                                         stage.path / role, reserve,
                                         known_alias(disk) ? disk.alias : fs::path{});
        }
    }

    valid(inventory(disks) == files, "guest disks changed during snapshot");
    write_private_json(stage.path / "manifest.json",
                       {{"schema", 1},
                        {"kind", "voyemu-machine-snapshot"},
                        {"name", name},
                        {"runtime_sha256", identity},
                        {"version", version()},
                        {"created_utc", utc_now()},
                        {"files", files}},
                       max_record);
    valid(fs::remove(stage.path / ".owner.json"), "snapshot staging owner marker missing");
    try {
        sync_dir(stage.path);
        valid(os::rename_exclusive(stage.path, set), "snapshot publication failed");
    } catch (const std::exception &) {
        write_private_json(stage.path / ".owner.json", {{"token", stage.token}});
        throw;
    }

    if (!os::sync_directory(set.parent_path())) {
        throw VoyemuError("MACHINE_SNAPSHOT_UNKNOWN",
                          "snapshot published but directory sync failed");
    }
}

// The snapshot name that a journal records, when it is a valid name, for the messages that ask
// to recover with it.
std::string journal_name(const Json &journal) {
    const auto name = journal.is_object() ? journal.value("name", Json()) : Json();

    return name.is_string() && valid_machine_snapshot_name(name.get<std::string>())
                   ? name.get<std::string>()
                   : std::string{};
}

// A snapshot that died before publication left its owned staging beside the snapshots of the
// machine. The configuration lock of the machine serializes every snapshot of it.
void remove_stale_snapshot_staging(const fs::path &directory) {
    if (!present(directory)) {
        return;
    }

    ordinary(directory);

    for (const auto &entry : fs::directory_iterator(directory)) {
        const auto name = entry.path().filename().string();

        if (!name.starts_with(".pending-")) {
            continue;
        }

        ordinary(entry.path());
        ordinary(entry.path() / ".owner.json");
        valid(fs::is_directory(entry.path()) &&
                      read_private_json(entry.path() / ".owner.json").value("kind", "") ==
                              "portable-runtime",
              "unexpected snapshot staging");
        fs::remove_all(entry.path());
        sync_dir(directory);
    }
}
} // namespace

void require_machine_restore_complete(const fs::path &seed) {
    if (!present(journal_path(seed))) {
        return;
    }

    std::string name;
    try {
        ordinary(journal_path(seed));
        name = journal_name(read_private_json(journal_path(seed), max_record));
    } catch (const std::exception &) { /* Ignored: an unreadable journal names no snapshot. */
    }

    throw VoyemuError("MACHINE_RESTORE_UNKNOWN",
                      name.empty()
                              ? "unfinished transaction; use machine restore with the original "
                                "name to recover"
                              : "unfinished transaction; run machine restore --name " + name +
                                        " to recover");
}

bool machine_restore_cold(const fs::path &seed, MachineGuest guest) {
    return !seed.empty() && present(cold_path(seed, guest));
}

void consume_machine_restore_cold(const fs::path &seed, MachineGuest guest) {
    // Failure to remove the marker is safe: the next start will also be cold.
    std::error_code error;

    fs::remove(cold_path(seed, guest), error);
    (void)os::sync_directory(seed);
}

Json machine_snapshot(const fs::path &root, const MachineIdentity &machine, const fs::path &seed,
                      const std::string &name, bool restore,
                      const std::function<void()> &before_inspection,
                      const std::function<void()> &after_replacement,
                      const std::function<void()> &after_staging) {
    valid(valid_machine_snapshot_name(name), "invalid snapshot name");
    ordinary(seed);
    const auto scoped = native_machine_directory(root, machine.profile, machine);
    portable_detail::PublicationLock config_lock(
            scoped.parent_path() / (scoped.filename().string() + ".configuration.lock"));

    if (before_inspection) {
        before_inspection();
    }

    const auto runtime = read_private_json_bytes(seed / "runtime.json", 128 * 1024);
    const auto manifest = Json::parse(runtime);
    valid(manifest.value("schema", 0) == 1 && manifest.at("kind") == "portable-guest-runtime" &&
                  manifest.at("profile") == machine.profile && manifest.contains("qnx"),
          "prepared Android and QNX machine required");
    const auto identity = sha256_bytes(runtime);
    const auto disks = machine_disks(seed, scoped / "android", manifest);
    const auto journal_file = journal_path(seed);
    const auto set = root / ".local/machine-snapshots" / machine.name / (name + ".snapshot");

    remove_stale_snapshot_staging(set.parent_path());

    if (present(journal_file)) {
        Json journal;
        try {
            ordinary(journal_file);
            journal = read_private_json(journal_file, max_record);
        } catch (const std::exception &error) {
            throw VoyemuError("MACHINE_RESTORE_UNKNOWN",
                              "recovery not completed: " + std::string(error.what()));
        }

        // A restore that died while staging changed no live file, so any operation cleans it up.
        const bool staging = journal.is_object() && journal.value("phase", "") == "staging";

        if (!restore && !staging) {
            require_machine_restore_complete(seed);
        }

        try {
            if (journal.at("schema") != 1 || (!staging && journal.at("name") != name) ||
                journal.at("runtime_sha256") != identity) {
                const auto recorded = journal_name(journal);

                throw VoyemuError("MACHINE_SNAPSHOT",
                                  "journal does not match this machine preparation and snapshot "
                                  "name" + (recorded.empty() ? std::string{}
                                                             : "; run machine restore --name " +
                                                                       recorded + " to recover"));
            }

            const auto token = journal.at("token").get<std::string>();
            valid(hex_text(token, 32), "unknown restore journal state");
            // The token names the staging directory that the restore made beside the installation
            // files before it swapped any of them; another installation has none.
            const Change content_change{scoped / "android" / "cache.img", nullptr, nullptr};
            const auto changes = changes_for(disks, seed, journal.at("before"), journal.at("after"),
                                             journal.at("aliases"),
                                             present(content_change.stage(token)));
            const auto outcome = finish_transaction(journal_file, journal, changes);

            if (!staging) {
                return {{"name", name}, {"status", outcome == "committed" ? "restored" : outcome}};
            }
        } catch (const std::exception &error) {
            throw VoyemuError("MACHINE_RESTORE_UNKNOWN",
                              "recovery not completed: " + std::string(error.what()));
        }
    }

    (void)inspect_portable_runtime(root, machine.profile, machine, seed);
    auto current = inventory(disks);

    if (!restore) {
        save_set(set, disks, current, name, identity);

        return {{"name", name}, {"status", "saved"}};
    }

    auto next = load_set(set, disks, name, identity);
    const auto token = random_token();
    const auto marker = Json{{"schema", 1}, {"restore", token}}.dump() + '\n';
    const Json marker_descriptor = {{"bytes", marker.size()}, {"sha256", sha256_bytes(marker)}};

    for (const auto &[role, guest] : {std::pair{"android-cold", MachineGuest::android},
                                      std::pair{"qnx-cold", MachineGuest::qnx}}) {
        const auto file = cold_path(seed, guest);
        current[role] = present(file) ? describe_file(file) : Json();
        next[role] = marker_descriptor;
    }

    Json aliases = Json::object();

    for (const auto &[role, disk] : disks) {
        if (known_alias(disk)) {
            aliases[role] = true;
        }
    }

    const auto changes = changes_for(disks, seed, current, next, aliases);
    Json journal = {{"schema", 1},        {"name", name},
                    {"token", token},     {"runtime_sha256", identity},
                    {"before", current},  {"after", next},
                    {"aliases", aliases}, {"phase", "staging"}};
    std::set<fs::path> staged_directories;
    try {
        valid(next.at("cache.img.qcow2").is_null() || !next.at("cache.img").is_null(),
              "snapshot cache overlay requires its raw cache");
        // The journal names the staging before it exists, so recovery removes it after a crash.
        write_journal(journal_file, journal);

        for (const auto &change : changes) {
            if ((change.before.is_null() && change.after.is_null()) ||
                staged_directories.contains(change.stage(token))) {
                continue;
            }

            ensure_private_directory(change.file.parent_path());
            ordinary(change.file.parent_path());
            valid(fs::create_directory(change.stage(token)), "private staging path already exists");
            staged_directories.insert(change.stage(token));
        }

        for (const auto &[role, disk] : disks) {
            if (!next.at(role).is_null()) {
                const Change change{disk.file, nullptr, nullptr};
                portable_detail::copy_sparse(set / role,
                                             next.at(role).at("sha256").get<std::string>(),
                                             change.new_file(token), reserve);
            }
        }

        for (const auto guest : {MachineGuest::android, MachineGuest::qnx}) {
            const Change change{cold_path(seed, guest), nullptr, nullptr};
            write_private_json_bytes(change.new_file(token), marker);
        }

        for (const auto &directory : staged_directories) {
            sync_dir(directory);
            sync_dir(directory.parent_path());
        }

        if (after_staging) {
            after_staging();
        }

        for (const auto &change : changes) {
            valid((present(change.file) ? describe_file(change.file, change.links) : Json()) ==
                          change.before,
                  "live file changed during staging");
        }

        valid(read_private_json_bytes(seed / "runtime.json", 128 * 1024) == runtime,
              "machine preparation changed during staging");
        journal["phase"] = "swapping";
        write_journal(journal_file, journal);

        for (const auto &change : changes) {
            if (!change.before.is_null()) {
                rename_synced(change.file, change.old_file(token));
            }

            if (!change.after.is_null()) {
                rename_synced(change.new_file(token), change.file);
            }

            if (after_replacement && (!change.before.is_null() || !change.after.is_null())) {
                after_replacement();
            }
        }
    } catch (const std::exception &error) {
        try {
            if (present(journal_file)) {
                finish_transaction(journal_file, journal, changes);
            } else {
                remove_staging(changes, token, &staged_directories);
            }
        } catch (const std::exception &rollback_error) {
            throw VoyemuError("MACHINE_RESTORE_UNKNOWN",
                              "restore failed; recovery incomplete: " +
                                      std::string(rollback_error.what()));
        }

        throw VoyemuError("MACHINE_RESTORE", "restore cancelled without changing guest data: " +
                                                     std::string(error.what()));
    }

    journal["phase"] = "committed";
    try {
        write_journal(journal_file, journal);
        finish_transaction(journal_file, journal, changes);
    } catch (const std::exception &error) {
        throw VoyemuError("MACHINE_RESTORE_UNKNOWN",
                          "restore finalization failed: " + std::string(error.what()));
    }

    return {{"name", name}, {"status", "restored"}};
}
} // namespace voyemu

#include "machine_lock.hpp"
#include "check.hpp"
#include "os/fs.hpp"
#include "os/path_encoding.hpp"
#include "os/process.hpp"
#include "session_terminal.hpp"
#include <thread>

namespace voyemu {
namespace {
namespace fs = std::filesystem;
constexpr auto marker = ".voyemu-epoch.json";

void require(bool ok, const char *reason = "machine busy or unfinished machine epoch") {
    if (!ok) {
        throw VoyemuError("SESSION_LOCK", reason);
    }
}

os::FileObject identity(const fs::path &path) {
    require(path.is_absolute() && path.lexically_normal() == path && fs::canonical(path) == path);

    for (const auto &part : os::ancestors(path)) {
        require(!fs::is_symlink(fs::symlink_status(part)) && !os::reparse_point(part));
    }

    const auto object = os::owned_file_object(path, true).object;

    if (!object) {
        throw VoyemuError("SESSION_LOCK", "machine directory identity unavailable");
    }

    return *object;
}

std::string epoch(const fs::path &seed, const fs::path &directory) {
    const auto machine = identity(seed);
    const auto session = identity(directory);
    const auto id = directory.filename().string();

    require(hex_text(id, 32));

    return Json{{"schema", 1},
                {"seed", path_utf8(seed)},
                {"session_id", id},
                {"directory", path_utf8(directory)},
                {"machine_object", {machine.volume, machine.index}},
                {"session_object", {session.volume, session.index}}}
            .dump();
}

void publish(const fs::path &path, const std::string &data) {
    os::ExclusiveFile file(path, false, os::ExclusiveFile::Owner::current_user);

    require(file.open() && file.write(data.data(), data.size()) && file.sync() && file.close() &&
                    os::sync_directory(path.parent_path()),
            "machine receipt publication failed");
}

Json process(std::int64_t pid) {
    const auto start = os::process_start_identity(pid);

    if (!start || start->empty()) {
        throw VoyemuError("SESSION_LOCK", "supervisor process identity unavailable");
    }

    return {{"pid", pid}, {"start", *start}};
}
} // namespace

MachineLaunchLock::MachineLaunchLock(const fs::path &seed, bool create) {
    if (!seed.empty()) {
        const auto object = identity(seed);
        launch_.emplace(seed / ".voyemu-launch.lock", create);
        require(identity(seed) == object);
    }
}

MachineSupervisorLock::MachineSupervisorLock(const fs::path &seed, bool create) : seed_(seed) {
    if (!seed.empty()) {
        const auto object = identity(seed);
        supervisor_.emplace(seed / ".voyemu-supervisor.lock", create);
        require(identity(seed) == object);
    }
}

bool machine_epoch_pending(const fs::path &seed) {
    return !seed.empty() && fs::symlink_status(seed / marker).type() != fs::file_type::not_found;
}

void MachineSupervisorLock::require_idle() const {
    require(!machine_epoch_pending(seed_), "unfinished machine epoch");
}

void MachineSupervisorLock::reserve(const fs::path &directory) const {
    publish(seed_ / marker, epoch(seed_, directory));
}

void authorize_machine_supervisor(const fs::path &seed, const fs::path &directory, std::int64_t pid,
                                  const std::string &launch_storage) {
    Json proof{{"seed", path_utf8(seed)},
               {"parent", process(os::current_process())},
               {"child", process(pid)}};

    if (!launch_storage.empty()) {
        proof["launch_storage"] = launch_storage;
    }

    write_private_json(directory / "machine-handoff.json", proof);
}

void require_machine_epoch(const fs::path &seed, const fs::path &directory) {
    const auto expected = epoch(seed, directory);
    const auto record = os::read_owned_file(seed / marker, expected.size());

    require(record.status == os::OwnedFile::Status::read && record.bytes == expected,
            "machine epoch marker missing or mismatched");
}

void MachineSupervisorLock::claim(const fs::path &directory) const {
    if (!seed_.empty()) {
        require_machine_epoch(seed_, directory);
    }

    const auto path = directory / "machine-handoff.json";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

    while (fs::symlink_status(path).type() == fs::file_type::not_found) {
        require(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    const auto proof = read_private_json(path, 4096);
    const auto &parent = proof.at("parent");
    require(proof.at("seed") == path_utf8(seed_) &&
            proof.at("child") == process(os::current_process()) &&
            parent == process(parent.at("pid").get<std::int64_t>()));

    if (!seed_.empty()) {
        require_machine_epoch(seed_, directory);
    }

    publish(directory / "machine-claimed.json", proof.dump());
}

void MachineSupervisorLock::finish(const fs::path &directory, const std::string &endpoint,
                                   const Json &terminal) const {
    const Json expected{{"session_id", directory.filename().string()}, {"endpoint", endpoint}};

    require(terminal_epoch(terminal, expected) && terminal.at("schema") == 1 &&
            session_cleanup_complete(terminal));
    require_machine_epoch(seed_, directory);
    require(fs::remove(seed_ / marker) && os::sync_directory(seed_));
}

Json recover_machine_epoch(const fs::path &root, const MachineIdentity &machine, const Json &record,
                           const fs::path &requested, const std::function<Json()> &recover) {
    const auto &profile = machine.profile;
    const auto id = record.at("session_id").get<std::string>();
    const auto directory = native_session_directory(root, profile, machine, id);
    const auto scoped = native_machine_directory(root, profile, machine);

    require(hex_text(id, 32) && record.at("profile") == profile && record.at("schema") == 1 &&
            path_from_utf8(record.at("directory").get<std::string>()) == directory &&
            read_private_json(scoped / "active" / (profile + ".json"), 4096) == record);
    const auto selection = directory / "machine-selection.json";
    Json pin;
    auto seed = root / "machines" / machine.name;

    if (fs::exists(fs::symlink_status(selection))) {
        pin = read_private_json(selection, 4096);
        require(canonical_machine_name(profile, pin.at("machine").get<std::string>()) ==
                machine.name);
        seed = path_from_utf8(pin.at("seed").get<std::string>());
    }

    require(!seed.empty() && (requested.empty() || requested == seed));

    if (pin.is_null() && requested.empty() && !machine.selected &&
        !fs::exists(fs::symlink_status(scoped / "activation.json")) &&
        !fs::exists(fs::symlink_status(seed / "runtime.json"))) {
        require(!machine_epoch_pending(seed));

        return recover();
    }

    const MachineLaunchLock launch(seed);
    const MachineSupervisorLock guests(seed);
    const auto activation = read_private_json(scoped / "activation.json");
    require(activation.at("schema") == 1 && activation.at("kind") == "runtime-configuration" &&
            (pin.is_null() || pin.at("manifest_sha256") == activation.at("manifest_sha256")) &&
            activation.at("profile") == profile &&
            canonical_machine_name(profile, activation.value("machine", "")) == machine.name &&
            path_from_utf8(activation.at("seed").get<std::string>()) == seed);

    if (!machine_epoch_pending(seed)) {
        const auto terminal = read_private_json(directory / "runtime.json");
        require(terminal_epoch(terminal, record) && session_cleanup_complete(terminal));
        const auto repeated = recover();
        require(terminal_epoch(repeated, record) && session_cleanup_complete(repeated));

        return repeated;
    }

    require_machine_epoch(seed, directory);
    const auto claim = read_private_json(directory / "machine-claimed.json", 4096);
    const auto owner = read_private_json(directory / "session-owner.json", 16384);
    require(owner.at("schema") == 1 &&
            claim == read_private_json(directory / "machine-handoff.json", 4096) &&
            claim.at("seed") == path_utf8(seed) && owner.at("session_id") == id &&
            owner.at("creator_pid") == claim.at("child").at("pid") &&
            path_from_utf8(owner.at("directory").get<std::string>()) == directory &&
            owner.at("origin") == "voyemu-native-supervisor");
    const auto terminal = recover();
    require(read_private_json(scoped / "active" / (profile + ".json"), 4096) == record);
    guests.finish(directory, record.at("endpoint").get<std::string>(), terminal);

    return terminal;
}
} // namespace voyemu

#include "error.hpp"
#include "os/orphan_guard_posix.hpp"
#include "os/process.hpp"
#include "os/stat_time.hpp"
#include "session.hpp"
#include "session_internal.hpp"
#include "session_process_identity.hpp"
#include "session_terminal.hpp"
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

// The stop of a POSIX session whose supervisor exited before its SDK; a Windows job ends with
// its supervisor.
namespace voyemu {
namespace {
using Clock = std::chrono::steady_clock;

session_detail::ProcessIdentityReader process_identity_reader() {
    return {os::process_start_identity, os::process_executable, os::process_arguments};
}

Json process_identity_record(std::int64_t pid, const std::string &start,
                             const std::filesystem::path &executable,
                             const std::vector<std::string> &arguments) {
    return {{"pid", pid},
            {"start", start},
            {"executable", executable.string()},
            {"arguments_sha256", sha256_bytes(Json(arguments).dump())}};
}

std::int64_t pid_of(const Json &record, const char *key) {
    const auto value = record.is_object() ? record.value(key, Json(0)) : Json(0);

    return value.is_number_integer() ? value.get<std::int64_t>() : 0;
}

session_detail::ProcessPresence presence(pid_t pid) {
    using session_detail::ProcessPresence;

    if (::getpgid(pid) != -1) {
        return ProcessPresence::present;
    }

    return errno == ESRCH ? ProcessPresence::absent : ProcessPresence::unknown;
}

Json socket_identity(const std::filesystem::path &endpoint) {
    struct stat status{};

    if (::lstat(endpoint.c_str(), &status) != 0) {
        if (errno == ENOENT) {
            return nullptr;
        }

        throw VoyemuError("SESSION_ENDPOINT_UNKNOWN", "cannot inspect control socket");
    }

    if (!S_ISSOCK(status.st_mode) || status.st_uid != ::geteuid() || (status.st_mode & 0077) ||
        status.st_nlink != 1) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "private owned control socket required");
    }

    return {{"device", status.st_dev},
            {"inode", status.st_ino},
            {"uid", status.st_uid},
            {"mode", status.st_mode},
            {"ctime_seconds", os::changed_time(status).tv_sec},
            {"ctime_ns", os::changed_time(status).tv_nsec}};
}

void verify_socket(const std::filesystem::path &directory, const std::string &session_id,
                   const std::filesystem::path &endpoint, const Json &identity) {
    if (identity.is_null() ||
        endpoint != session_detail::session_control_endpoint(directory, session_id)) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "control socket path differs");
    }

    const auto receipt = read_private_json(directory / "control-socket.json", 4096);

    if (receipt.value("schema", 0) != 1 ||
        receipt.value("session_id", std::string{}) != session_id ||
        receipt.value("endpoint", std::string{}) != endpoint.string() ||
        receipt.value("identity", Json()) != identity) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "control socket identity changed");
    }
}

void retire_endpoint(const std::filesystem::path &directory, const std::string &session_id,
                     const std::filesystem::path &endpoint) {
    const auto identity = socket_identity(endpoint);

    if (identity.is_null()) {
        return;
    }

    verify_socket(directory, session_id, endpoint, identity);
    ensure_private_directory(endpoint.parent_path());
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto text = endpoint.string();

    if (text.size() >= sizeof address.sun_path) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "control socket path too long");
    }

    std::memcpy(address.sun_path, text.c_str(), text.size() + 1);
    const auto fd = ::socket(AF_UNIX, SOCK_STREAM, 0);

    if (fd < 0) {
        throw VoyemuError("SESSION_ENDPOINT_UNKNOWN", "cannot probe control socket");
    }

    if (::fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        ::close(fd);
        throw VoyemuError("SESSION_ENDPOINT_UNKNOWN", "cannot bound control socket probe");
    }

    const auto connected = ::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address);
    const auto failure = errno;
    ::close(fd);

    if (connected == 0 || failure != ECONNREFUSED || socket_identity(endpoint) != identity) {
        throw VoyemuError("SESSION_ENDPOINT_UNKNOWN", "control socket absence not proven");
    }

    if (::unlink(endpoint.c_str()) != 0) {
        throw VoyemuError("SESSION_ENDPOINT_UNKNOWN", "cannot retire owned stale control socket");
    }
}
} // namespace

void session_detail::verify_control_endpoint(const std::filesystem::path &directory,
                                             const std::string &session_id,
                                             const std::filesystem::path &endpoint) {
    if (endpoint != session_control_endpoint(directory, session_id)) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "control socket path differs");
    }

    const auto identity = socket_identity(endpoint);

    if (identity.is_null()) {
        // A terminal publication racing this read can still satisfy a status request.
        throw VoyemuError("IPC_CONNECT", "control socket absent");
    }

    verify_socket(directory, session_id, endpoint, identity);
}

Json session_detail::read_launch_process_identity(std::int64_t pid,
                                                  const ProcessIdentityReader &reader,
                                                  const std::optional<std::string> &expected_start,
                                                  std::chrono::milliseconds wait) {
    const auto exited = [] {
        return VoyemuError("SESSION_PROCESS_EXITED",
                           "launched process exited before its identity was read");
    };
    const auto changed = [] {
        return VoyemuError("SESSION_PROCESS_IDENTITY_UNKNOWN", "launched process birth changed");
    };
    const auto start = reader.start(pid);

    if (!start) {
        throw exited();
    }

    if (expected_start && start != expected_start) {
        throw changed();
    }

    // A process publishes its PID before its image is complete: Linux exposes an empty argv while
    // the new image is set up, and a child that execs again repeats that state. A loaded host can
    // deschedule it there for long, so the read retries until the deadline while the same birth
    // lives, and takes the executable and arguments of one image.
    const auto deadline = Clock::now() + wait;
    auto pause = std::chrono::milliseconds(1);
    std::string unavailable;

    for (;;) {
        const auto executable = reader.executable(pid);
        const auto arguments = reader.arguments(pid);
        const auto current = reader.start(pid);

        if (!current) {
            throw exited();
        }

        if (current != start) {
            throw changed();
        }

        if (executable.empty() || arguments.empty()) {
            unavailable = executable.empty() ? "launched process executable unavailable"
                                             : "launched process arguments unavailable";
        } else if (reader.executable(pid) != executable) {
            unavailable = "launched process image changed during the read";
        } else {
            return process_identity_record(pid, *start, executable, arguments);
        }

        const auto now = Clock::now();

        if (now >= deadline) {
            throw VoyemuError("SESSION_PROCESS_IDENTITY_UNKNOWN",
                              unavailable + " within " + std::to_string(wait.count()) + " ms");
        }

        std::this_thread::sleep_for(std::min<Clock::duration>(pause, deadline - now));
        pause = std::min(pause * 2, std::chrono::milliseconds(50));
    }
}

Json session_process_identity(std::int64_t pid) {
    const auto start = os::process_start_identity(pid);
    const auto executable = os::process_executable(pid);
    const auto arguments = os::process_arguments(pid);

    if (!start || executable.empty() || arguments.empty() ||
        os::process_start_identity(pid) != start) {
        throw VoyemuError("SESSION_PROCESS_IDENTITY_UNKNOWN",
                          "launched process identity unavailable");
    }

    return process_identity_record(pid, *start, executable, arguments);
}

void record_session_process(const std::filesystem::path &directory, const std::string &session_id,
                            std::int64_t pid, std::uint64_t nonce,
                            const std::string &launch_intent) {
    const auto path = directory / "host-processes.json";
    auto receipt =
            std::filesystem::exists(path)
                    ? read_private_json(path, 65536)
                    : Json{{"schema", 1}, {"session_id", session_id}, {"processes", Json::array()}};

    if (receipt.value("schema", 0) != 1 || receipt.at("session_id") != session_id) {
        throw VoyemuError("SESSION_OWNER", "host process receipt epoch differs");
    }

    if (receipt.contains("pending_launch")
                ? launch_intent.empty() ||
                          receipt.at("pending_launch").value("intent", std::string{}) !=
                                  launch_intent
                : !launch_intent.empty()) {
        throw VoyemuError("SESSION_PROCESS_PENDING_UNKNOWN", "launch registration intent differs");
    }

    auto identity = !launch_intent.empty() ? session_detail::read_launch_process_identity(
                                                     pid, process_identity_reader())
                                           : session_process_identity(pid);
    identity["nonce"] = nonce;
    auto &processes = receipt["processes"];
    processes.erase(std::remove_if(processes.begin(), processes.end(),
                                   [](const auto &process) {
                                       const auto pid = pid_of(process, "pid");

                                       return pid > 1 && pid <= std::numeric_limits<pid_t>::max() &&
                                              presence(static_cast<pid_t>(pid)) ==
                                                      session_detail::ProcessPresence::absent;
                                   }),
                    processes.end());
    processes.push_back(std::move(identity));
    receipt.erase("pending_launch");
    write_private_json(path, receipt);
}

static ChildProcess registered_child(const ProcessSpec &spec,
                                     const std::filesystem::path &directory,
                                     const std::string &session_id, std::uint64_t nonce,
                                     bool bound) {
    const auto path = directory / "host-processes.json";
    auto receipt =
            std::filesystem::exists(path)
                    ? read_private_json(path, 65536)
                    : Json{{"schema", 1}, {"session_id", session_id}, {"processes", Json::array()}};

    if (receipt.value("schema", 0) != 1 || receipt.at("session_id") != session_id ||
        receipt.contains("pending_launch")) {
        throw VoyemuError("SESSION_PROCESS_PENDING_UNKNOWN", "previous host launch is unresolved");
    }

    const auto intent = random_token();
    receipt["pending_launch"] = {
            {"intent", intent}, {"executable", spec.executable.string()}, {"nonce", nonce}};
    write_private_json(path, receipt);
    ChildProcess child;

    try {
        child = bound ? ChildProcess::launch_bound(spec) : ChildProcess::launch(spec);
    } catch (const VoyemuError &failure) {
        // A broken ownership handshake can leave an unregistered process.
        if (failure.code() == "PROCESS_OWNER_UNKNOWN") {
            throw;
        }

        receipt.erase("pending_launch");
        write_private_json(path, receipt);
        throw;
    }

    record_session_process(directory, session_id, child.pid(), nonce, intent);

    return child;
}

ChildProcess launch_session_window(const ProcessSpec &spec, const std::filesystem::path &directory,
                                   const std::string &session_id) {
    return registered_child(spec, directory, session_id, 0, true);
}

ChildProcess launch_session_process(const ProcessSpec &spec, const std::filesystem::path &directory,
                                    const std::string &session_id, std::uint64_t nonce) {
    return registered_child(spec, directory, session_id, nonce, false);
}

void record_session_endpoint(const std::filesystem::path &directory, const std::string &session_id,
                             const std::filesystem::path &endpoint) {
    const auto identity = socket_identity(endpoint);

    if (identity.is_null()) {
        throw VoyemuError("SESSION_ENDPOINT_OWNER", "bound control socket required");
    }

    write_private_json(directory / "control-socket.json", {{"schema", 1},
                                                           {"session_id", session_id},
                                                           {"endpoint", endpoint.string()},
                                                           {"identity", identity}});
}

Json android_launch_identity(std::int64_t pid) {
    // An SDK that already exited has no identity to record; recovery then never signals its PID.
    const auto start = os::process_start_identity(pid);

    if (!start) {
        return Json::object();
    }

    Json identity;

    try {
        identity = session_detail::read_launch_process_identity(pid, process_identity_reader(),
                                                                start);
    } catch (const VoyemuError &error) {
        if (error.code() != "SESSION_PROCESS_EXITED") {
            throw;
        }

        return Json::object();
    }

    return {{"sdk_start", *start}, {"sdk_identity", std::move(identity)}};
}

static void update_android_launch_identity(const std::filesystem::path &directory,
                                           const std::string &session_id, std::int64_t pid,
                                           std::uint64_t generation,
                                           const std::filesystem::path &launcher,
                                           const std::filesystem::path &backend,
                                           bool advance_generation, unsigned port = 0,
                                           bool publish = true) {
    const auto path = directory / "session-owner.json";
    auto owner = read_private_json(path, 16384);
    auto &processes = owner["android_processes"];
    const auto identity = session_process_identity(pid);
    const auto arguments = os::process_arguments(pid);
    const auto start = identity.at("start").get<std::string>();

    if (owner.value("schema", 0) != 1 || owner.value("session_id", std::string{}) != session_id ||
        owner.value("origin", std::string{}) != "voyemu-native-supervisor" ||
        owner.value("directory", std::string{}) !=
                std::filesystem::absolute(directory).lexically_normal().string() ||
        owner.value("creator_pid", std::int64_t{0}) != os::current_process() ||
        processes.value("phase", std::string{}) != "recorded" ||
        processes.value("generation", std::uint64_t{0}) != generation ||
        pid_of(processes, "sdk_pid") != pid ||
        (port && (processes.value("console_port", 0u) != port ||
                  processes.value("adbd_port", 0u) != port + 1)) ||
        processes.value("sdk_start", std::string{}) != start ||
        !processes.contains("sdk_identity") || pid_of(processes.at("sdk_identity"), "pid") != pid ||
        processes.at("sdk_identity").value("start", std::string{}) != start ||
        std::find(arguments.begin(), arguments.end(), "qemu.voyemu.token=" + session_id) ==
                arguments.end() ||
        sha256_bytes(Json(arguments).dump()) !=
                identity.at("arguments_sha256").get<std::string>() ||
        os::process_start_identity(pid) != std::optional<std::string>(start)) {
        throw VoyemuError("ANDROID_PROCESS_IDENTITY_UNKNOWN",
                          "authenticated SDK launch receipt differs");
    }

    const auto &previous = processes.at("sdk_identity");

    if (advance_generation) {
        if (previous != identity || generation == std::numeric_limits<std::uint64_t>::max()) {
            throw VoyemuError("ANDROID_PROCESS_IDENTITY_UNKNOWN",
                              "SDK process changed before guest reboot generation advance");
        }

        processes["generation"] = generation + 1;
        write_private_json(path, owner);

        return;
    }

    if (previous == identity) {
        return;
    }

    std::error_code launcher_error, backend_error;
    const auto launched = std::filesystem::canonical(launcher, launcher_error);
    const auto target = std::filesystem::canonical(backend, backend_error);

    if (launcher_error || backend_error || launched == target ||
        previous.value("executable", std::string{}) != launched.string() ||
        identity.at("executable") != target.string()) {
        throw VoyemuError("ANDROID_PROCESS_IDENTITY_UNKNOWN",
                          "SDK exec is not the prepared launcher-to-backend transition");
    }

    if (publish) {
        processes["sdk_identity"] = identity;
        write_private_json(path, owner);
    }
}

void refresh_android_launch_identity(const std::filesystem::path &directory,
                                     const std::string &session_id, std::int64_t pid,
                                     std::uint64_t generation,
                                     const std::filesystem::path &launcher,
                                     const std::filesystem::path &backend, unsigned port,
                                     bool publish) {
    update_android_launch_identity(directory, session_id, pid, generation, launcher, backend, false,
                                   port, publish);
}

void advance_android_launch_generation(const std::filesystem::path &directory,
                                       const std::string &session_id, std::int64_t pid,
                                       std::uint64_t generation) {
    update_android_launch_identity(directory, session_id, pid, generation, {}, {}, true);
}

void await_session_resources(const std::filesystem::path &directory, Clock::time_point deadline) {
    const auto released = [&] {
        for (const auto &path : {directory, directory / "android.log", directory / "qnx-ram.bin"}) {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);

            if (path != directory && status.type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (error || std::filesystem::is_symlink(status) ||
                (path == directory ? !std::filesystem::is_directory(status)
                                   : !std::filesystem::is_regular_file(status)) ||
                os::file_use(path) != os::FileUse::unused) {
                return false;
            }
        }

        return true;
    };

    session_detail::await_release(released, [&] {
        if (Clock::now() >= deadline) {
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        return true;
    });
}

namespace {
struct OrphanReceipts {
    Json owner, runtime, processes, sdk;
};

OrphanReceipts orphan_receipts(const std::filesystem::path &directory,
                               const std::string &session_id, const std::string &endpoint) {
    session_detail::require_orphan(
            endpoint == session_detail::session_control_endpoint(directory, session_id).string());
    const auto owner = read_private_json(directory / "session-owner.json", 16384);

    if (owner.value("schema", 0) != 1 || owner.value("session_id", std::string{}) != session_id ||
        owner.value("origin", std::string{}) != "voyemu-native-supervisor" ||
        std::filesystem::path(owner.value("directory", std::string{})) !=
                std::filesystem::absolute(directory).lexically_normal()) {
        throw VoyemuError("SESSION_OWNER", "session receipt differs");
    }

    const auto runtime_path = directory / "runtime.json";
    auto runtime =
            std::filesystem::symlink_status(runtime_path).type() !=
                            std::filesystem::file_type::not_found
                    ? read_private_json(runtime_path, 1024 * 1024)
                    : Json{{"schema", 1}, {"session_id", session_id}, {"endpoint", endpoint}};

    if (runtime.value("schema", 0) != 1 ||
        runtime.value("session_id", std::string{}) != session_id ||
        runtime.value("endpoint", std::string{}) != endpoint) {
        throw VoyemuError("SESSION_OWNER", "runtime epoch differs");
    }

    const auto host_path = directory / "host-processes.json";
    auto hosts = Json::array();

    if (std::filesystem::symlink_status(host_path).type() !=
        std::filesystem::file_type::not_found) {
        const auto receipt = read_private_json(host_path, 65536);

        if (receipt.value("schema", 0) != 1 || receipt.at("session_id") != session_id ||
            !receipt.at("processes").is_array()) {
            throw VoyemuError("SESSION_OWNER", "host process receipt differs");
        }

        if (receipt.contains("pending_launch")) {
            throw VoyemuError("SESSION_PROCESS_PENDING_UNKNOWN",
                              "host launch registration was interrupted");
        }

        hosts = receipt.at("processes");
    }

    const auto processes = owner.value("android_processes", Json::object());

    if (processes.value("phase", std::string{}) == "launch_pending") {
        throw VoyemuError("ANDROID_STOP_IDENTITY_UNKNOWN",
                          "SDK or window launch registration was interrupted");
    }

    // The owner channel closes at supervisor exit. Its sole waiter can still be
    // reaping the SDK or window. Wait for absence, never signal a receipt PID.
    const auto creator = pid_of(owner, "creator_pid");
    session_detail::require_orphan(creator > 1 && creator <= std::numeric_limits<pid_t>::max());

    if (runtime.value("stopped", false)) {
        const auto end = Clock::now() + std::chrono::milliseconds(500);

        while (presence(creator) == session_detail::ProcessPresence::present &&
               Clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    if (presence(creator) == session_detail::ProcessPresence::absent) {
        const auto deadline = Clock::now() + std::chrono::seconds(3);
        const auto await = [&](const Json &entry, const char *key) {
            const auto pid = pid_of(entry, key);

            while (pid > 1 && pid <= std::numeric_limits<pid_t>::max() &&
                   presence(pid) == session_detail::ProcessPresence::present &&
                   Clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        };
        await(processes, "sdk_pid");
        await(processes, "frontend_pid");

        for (const auto &host : hosts) {
            await(host, "pid");
        }
    }

    auto sdk = session_detail::with_absent_processes(owner, runtime, hosts, presence, [&] {
        Json result{{"receipt", !processes.empty()}, {"signal", nullptr}};

        if (!processes.empty()) {
            result["pid"] = processes.at("sdk_pid");
            result["start"] = processes.value("sdk_start", std::string{});
            result["terminal"] = true;
        }

        return result;
    });

    return {owner, std::move(runtime), processes, std::move(sdk)};
}
} // namespace

void session_detail::verify_stopped_processes(const std::filesystem::path &directory,
                                              const std::string &id, const std::string &endpoint) {
    require_orphan(orphan_receipts(directory, id, endpoint).runtime.value("stopped", false));
}

Json stop_orphaned_session(const std::filesystem::path &directory, const std::string &session_id,
                           const std::string &endpoint, const std::function<void()> &verify) {
    auto [owner, runtime, processes, sdk] = orphan_receipts(directory, session_id, endpoint);
    const auto runtime_path = directory / "runtime.json";
    await_session_resources(directory, Clock::now() + std::chrono::seconds(10));

    if (runtime.contains("deliveries") &&
        runtime.at("deliveries").value("qnx", Json::object()).contains("cleanup") &&
        !session_cleanup_complete(runtime)) {
        throw VoyemuError("SESSION_STOP_RESOURCES_UNKNOWN", "QNX cleanup not confirmed");
    }

    if (!session_detail::android_release_recorded(runtime) && processes.contains("console_port") &&
        processes.contains("adbd_port")) {
        const bool released = tcp_port_free(processes.at("console_port").get<unsigned>()) &&
                              tcp_port_free(processes.at("adbd_port").get<unsigned>());
        sdk["ports_released"] = released;

        if (!released) {
            throw VoyemuError("ANDROID_STOP_PORT_UNKNOWN",
                              "recorded Android console/adbd port release could not be proven");
        }
    }

    if (verify) {
        verify();
    }

    const auto confirmed = orphan_receipts(directory, session_id, endpoint);
    session_detail::require_orphan(confirmed.owner == owner && confirmed.runtime == runtime);
    retire_endpoint(directory, session_id, endpoint);

    auto terminal = runtime;
    auto &terminal_deliveries = terminal["deliveries"];

    if (terminal_deliveries.contains("qnx")) {
        auto &qnx = terminal_deliveries["qnx"];
        const auto status = qnx.value("status", std::string{});
        const bool launched = pid_of(owner, "qnx_pid") > 1 || pid_of(runtime, "qnx_pid") > 1 ||
                              pid_of(qnx, "pid") > 1;

        if (launched && (status == "booting" || status == "graphics_running")) {
            qnx["status"] = "host_terminal";
        }
    }

    if (terminal_deliveries.contains("frontend")) {
        auto &frontend = terminal_deliveries["frontend"];
        const bool launched = pid_of(frontend, "pid") > 1 || pid_of(processes, "frontend_pid") > 1;

        if (launched && frontend.value("status", std::string{}) == "started") {
            frontend["status"] = "host_terminal";
        }
    }

    if (runtime.value("stopped", false)) {
        if (terminal != runtime) {
            if (verify) {
                verify();
            }

            write_private_json(runtime_path, terminal);
        }

        return terminal;
    }

    terminal["stopped"] = true;
    auto &android = terminal["deliveries"]["android"];
    android["status"] = "host_terminal";
    android["powered"] = false;
    android["shutdown"] = {{"mode", "host_recovery"},
                           {"wrapper_terminal", true},
                           {"guest_shutdown_unverified", true}};
    terminal["host_recovery"] = {{"schema", 1},
                                 {"session_id", session_id},
                                 {"supervisor", "exited"},
                                 {"sdk", sdk},
                                 {"guest_shutdown_unverified", true}};

    if (verify) {
        verify();
    }

    write_private_json(runtime_path, terminal);

    return terminal;
}
} // namespace voyemu

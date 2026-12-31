#include "logging.hpp"
#include "cli_messages.hpp"
#include "error.hpp"
#include "os/clock.hpp"
#include "os/fs.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>
namespace voyemu::logging {
namespace {
std::atomic<bool> human_output = false, verbose_output = false;
std::mutex console;
// The code points of the live line on the console, 0 without one.
std::size_t live_width = 0;

// The log file of open_file(), guarded by console.
std::unique_ptr<os::ExclusiveFile> &journal() {
    static std::unique_ptr<os::ExclusiveFile> file;

    return file;
}

constexpr std::size_t kept_files = 20;

bool among(std::string_view text, std::initializer_list<std::string_view> values) {
    return std::find(values.begin(), values.end(), text) != values.end();
}

// Command records and --verbose use the same closed vocabulary. Never infer that an
// arbitrary string is safe because its key looks familiar or its text fits a pattern.
bool command_event(std::string_view component, std::string_view event) {
    return (component == "cli" && among(event, {"command.started", "command.failed"})) ||
           (component == "disk" && event == "space short") ||
           (component == "download" &&
            among(event, {"cached file verified again", "local asset installed"})) ||
           (component == "build" &&
            among(event, {"build output retained", "build outputs released"})) ||
           (component == "prepare" &&
            among(event, {"candidate phase", "candidate command begin", "candidate command end",
                          "serving adbd lifetime verified", "HOME role request acknowledged",
                          "rich UI observation rejected", "wallpaper attempt",
                          "wallpaper ADB transport lost", "native component downloaded",
                          "startup_video.undecoded", "startup_video.frames", "font.cyrillic",
                          "fonts.exported"})) ||
           (component == "android" && among(event, {"adb.completed", "clock.caller"})) ||
           (component == "progress" && cli::progress_message(event)) ||
           (component == "qnx" && among(event, {"checkpoint.selected", "qmp.cont"}));
}

Json command_fields(std::string_view event, const Json &fields) {
    Json result = Json::object();

    for (const auto &[key, value] : fields.items()) {
        const bool allowed_integer =
                value.is_number_integer() &&
                ((event == "qmp.cont" && key == "generation") ||
                 among(key, {"boot", "attempt", "count", "files", "bytes", "free", "needed",
                             "margin"}) ||
                 among(key,
                       {"retained", "released_bytes", "exit_code", "elapsed_ms", "timeout_ms"}) ||
                 among(key, {"requested_timeout_ms", "effective_timeout_ms", "output_bytes",
                             "host_elapsed_ms", "target_utc_ms", "host_steady_start_ms",
                             "validation_ms", "omitted_ram_loaders", "omitted_ram_loader_bytes"}));

        if (allowed_integer || (value.is_boolean() && among(key, {"timed_out", "decoded"}))) {
            result[key] = value;
        } else if (value.is_string()) {
            const auto &text = value.get_ref<const std::string &>();

            if ((key == "operation" && event == "command.started" &&
                 among(text, {"deps", "build", "export", "start", "restart", "stop", "patch",
                              "snapshot", "restore"})) ||
                (key == "operation" && event.starts_with("candidate command ") &&
                 among(text, {"adb", "disk_image", "apk_metadata", "helper"})) ||
                (key == "operation" && event == "clock.caller" && text == "alarm.set-time") ||
                (key == "operation" && event == "adb.completed" &&
                 (among(text, {"unknown", "push", "emu.avd", "emu.kill", "emu.multidisplay",
                               "emu.other"}) ||
                  among(text, {"shell.other", "shell.getprop", "shell.content", "shell.dumpsys",
                               "shell.cmd", "shell.am", "shell.service", "shell.sync",
                               "shell.boot_id"}))) ||
                (key == "phase" && among(text, {"launch", "exception", "result"})) ||
                (key == "phase" && event == "candidate phase" &&
                 (among(text,
                        {"booting", "selinux-emulator", "selinux-layer", "selinux-relabel"}) ||
                  among(text,
                        {"system-install", "native-bridge", "boot-image-compile",
                         "boot-image-relocation", "system-server-compile", "original-navi-storage",
                         "data-apk-install", "configure", "persist"}) ||
                  among(text, {"home-establish", "vehicle-art-verify", "avm-art-verify",
                               "launcher-art-verify", "cold-verification", "rich-ui-observation",
                               "native-frame-capture", "portable-export", "complete-stopped"}))) ||
                (key == "status" && among(text, {"ok", "failed", "timeout", "exception"})) ||
                (event == "qmp.cont" && key == "result" &&
                 among(text, {"acknowledged", "running_observed", "unknown", "rejected"})) ||
                (key == "mode" && among(text, {"cold", "restore"})) ||
                (key == "code" && event == "rich UI observation rejected" &&
                 among(text, {"window_changed", "snapshot_busy"})) ||
                (key == "code" && event == "space short" &&
                 among(text, {"DOWNLOAD_SPACE", "ZIP_SPACE", "SDK_SPACE", "FETCH_DISK_SPACE",
                              "JAVA_TOOLCHAIN", "EXT4_IMAGE", "UPDATE_IMAGE_DISK_RESERVE",
                              "UPDATE_IMAGE_DISK_PREFLIGHT", "QNX_IMPORT_DISK_RESERVE",
                              "QNX_IMPORT_DISK_PREFLIGHT"}))) {
                result[key] = value;
            }
        }
    }

    return result;
}

// These private event streams have their own consumers (startup, stop, rendering and
// observer measurements). They are never copied to a command log or a verbose line.
bool local_event(std::string_view component, std::string_view event) {
    if (component == "graphics") {
        return among(event, {"producer.started", "producer.stopped", "navigation.feed_closed",
                             "navigation.feed_opened", "checkpoint.replayed", "theme.request",
                             "renderer.selected", "input.wake_rejected", "input.wake",
                             "rpc.profile", "rpc.api-profile", "rpc.header_failed",
                             "rpc.owner_failed", "rpc.dispatch_fault", "rpc.failed"}) ||
               among(event, {"screen.input_ack", "screen.draw_probe", "screen.uniform_probe",
                             "screen.uniform1_probe", "screen.uniform2_probe", "screen.state_probe",
                             "screen.matrix_probe", "screen.upload_probe",
                             "screen.depth_reissue_probe", "screen.composite_probe"}) ||
               among(event, {"screen.geometry_replay_skip", "screen.geometry_replay_probe",
                             "screen.draw_state_probe", "screen.buffer_probe", "screen.bind_probe",
                             "screen.teximage_probe", "screen.mask"}) ||
               among(event, {"screen.mcd_candidate", "screen.nav_dlt", "screen.nav_receipt",
                             "screen.nav_post", "screen.sample", "screen.clear_probe",
                             "screen.readback_probe", "screen.shader_probe", "screen.first_frame"});
    }

    return (component == "android" &&
            (among(event, {"startup.clock", "startup.action", "startup.adb_response",
                           "startup.clock_set_failure", "bootstrap.boot_observation",
                           "audio.configured", "identity.unavailable", "identity.waiting",
                           "identity.proven", "identity.interrupted", "usb.attached",
                           "usb.detached", "usb.release_failed"}) ||
             among(event, {"state.revision_advanced", "language.changed", "appearance.changed",
                           "wheel.terminal_unavailable", "checkpoint.save_failed",
                           "checkpoint.save_skipped", "checkpoint.fingerprint_failed",
                           "canvas.refresh_submitted", "stop.host_only_failed",
                           "stop.port_probe_failed"}))) ||
           (component == "qnx" &&
            among(event,
                  {"checkpoint.selected", "checkpoint.vm_ready", "checkpoint.worker_started",
                   "checkpoint.runtime_failed", "checkpoint.restore_failed",
                   "checkpoint.quarantine_failed", "checkpoint.verification_write_failed",
                   "producer.unclean_retirement", "producer.retired", "producer.identity_failure",
                   "guest.startup", "presentation.acknowledged", "cluster.close", "cleanup.failed",
                   "frame_grpc.start_failed", "frame_grpc.discovery_cleanup_failed"})) ||
           (component == "navigation" &&
            among(event, {"producer.revoke_failed", "producer.rejected", "admission.measured",
                          "producer.step_failed"})) ||
           (component == "control" &&
            among(event, {"pipe.tick_slow", "pipe.serve_started", "pipe.instance_gap",
                          "pipe.recreated", "pipe.listen", "pipe.accepted", "pipe.saturated",
                          "job.begin", "job.end", "lock.wait"})) ||
           (component == "session" &&
            among(event, {"terminal.stop_failed", "terminal.adb_shutdown_timeout",
                          "terminal.frame_grpc_close_failed"})) ||
           (component == "supervisor" && among(event, {"android.started", "session.stopped"})) ||
           (component == "observer" && event == "observer_wire_timeout") ||
           (component == "test-api" && event == "operation.failed") ||
           (component == "lifecycle" && event == "session.stop") ||
           (component == "vehicle" && event == "power.state") ||
           (component == "native_backend" && event == "request.failed") ||
           (component == "frontend" && among(event, {"window.exited", "window.stop_request_failed",
                                                     "qnx.first_frame.accepted"})) ||
           (component == "media" &&
            among(event, {"display_power.recheck_pending", "stream.retry", "transport.mmap_ready",
                          "transport.raw_fallback"})) ||
           (component == "window" &&
            among(event,
                  {"language.using_preferred", "language.save_failed", "screens_window.closed",
                   "screens_window.opened", "placement.using_first_launch", "placement.save_failed",
                   "site.open_failed", "startup_video.started", "startup_video.failed",
                   "startup_video.ended"}));
}

bool local_field(std::string_view event, std::string_view key, const Json &value) {
    if (key == "nonce" || key == "token" || key == "serial") {
        return false;
    }

    if (value.is_number() || value.is_boolean() || value.is_null()) {
        return true;
    }

    if (value.is_structured()) {
        return (event == "rpc.profile" && key == "wire") ||
               (event == "rpc.api-profile" && key == "api") ||
               (event == "rpc.header_failed" && key == "header_words") ||
               (event == "stop.host_only_failed" && among(key, {"console_probe", "adb_probe"})) ||
               (key == "phases" && among(event, {"producer.rejected", "admission.measured",
                                                 "producer.step_failed"})) ||
               (event.starts_with("screen.") && value.is_array() &&
                std::all_of(value.begin(), value.end(), [](const Json &item) {
                    return item.is_number();
                }));
    }

    if (!value.is_string()) {
        return false;
    }

    const auto &text = value.get_ref<const std::string &>();

    if (key == "code" && among(event, {"operation.failed", "producer.step_failed"})) {
        return !text.empty() && message_code(text + ":") == text;
    }

    if (key == "error" && event == "producer.stopped") {
        return among(text, {"Published RPC page header", "Published RPC page owner",
                            "GRAPHICS: Worker disposition identity"});
    }

    // The following fields come from closed classifiers or local event protocols, not
    // exception messages, request arguments or process output.
    return (event == "session.stop" && among(key, {"phase", "session_id"})) ||
           (event == "observer_wire_timeout" && among(key, {"phase", "op"})) ||
           (event == "renderer.selected" && among(key, {"vendor", "renderer", "version"})) ||
           (event == "theme.request" && key == "action") ||
           (event == "rpc.dispatch_fault" && key == "category") ||
           (event == "guest.startup" && key == "marker") ||
           (event == "checkpoint.selected" && among(key, {"mode", "verification"})) ||
           (event == "audio.configured" && among(key, {"output", "input", "state", "microphone",
                                                       "microphone_reason", "engine"})) ||
           (event == "appearance.changed" && key == "scheme") ||
           (event == "wheel.terminal_unavailable" && among(key, {"button", "phase"})) ||
           (event == "producer.step_failed" && key == "phase") ||
           (event == "admission.measured" && key == "view") ||
           (event.starts_with("startup.") &&
            among(key, {"stage", "action_sha256", "frame_observation", "diagnostic_code",
                        "diagnostic_message", "timestamp_basis"})) ||
           (key == "reason" &&
            among(event,
                  {"checkpoint.selected", "checkpoint.save_skipped", "checkpoint.runtime_failed",
                   "checkpoint.restore_failed", "checkpoint.quarantine_failed",
                   "checkpoint.verification_write_failed", "producer.stopped", "producer.rejected",
                   "navigation.feed_closed", "cluster.close", "audio.configured"}));
}

void local_fields(std::string_view event, Json &fields) {
    for (auto it = fields.begin(); it != fields.end();) {
        if (local_field(event, it.key(), it.value())) {
            ++it;
        } else {
            it = fields.erase(it);
        }
    }
}
} // namespace

void human_console(bool enabled) {
    human_output = enabled;
}

void verbose(bool enabled) {
    verbose_output = enabled;
}

std::filesystem::path open_file(const std::filesystem::path &directory, std::string_view command) {
    return open_file(directory, command, std::chrono::system_clock::now());
}

std::filesystem::path open_file(const std::filesystem::path &directory, std::string_view command,
                                std::chrono::system_clock::time_point started) {
    ensure_private_directory(directory);
    auto time = std::chrono::system_clock::to_time_t(started);
    const auto local = os::local_calendar(time);
    std::ostringstream name;
    name << command << '-' << std::put_time(&local, "%Y%m%d-%H%M%S");
    const auto stem = name.str();
    std::filesystem::path path;
    {
        std::lock_guard lock(console);
        journal().reset();

        for (std::size_t suffix = 0;; ++suffix) {
            const auto slot = suffix == 0 ? stem : stem + "-" + std::to_string(suffix);
            path = directory / (slot + ".log");
            auto file = std::make_unique<os::ExclusiveFile>(
                    path, true, os::ExclusiveFile::Owner::current_user,
                    os::ExclusiveFile::Retention::while_open);

            if (file->open()) {
                journal() = std::move(file);
                break;
            }

            if (!file->already_exists()) {
                return {};
            }
        }
    }
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;

    for (const auto &entry : std::filesystem::directory_iterator(directory)) {
        std::error_code ignored;

        if (entry.path().extension() != ".log" ||
            !std::filesystem::is_regular_file(entry.symlink_status(ignored))) {
            continue;
        }

        const auto modified = entry.last_write_time(ignored);

        if (!ignored) {
            files.emplace_back(modified, entry.path());
        }
    }

    // Newest first; the file just opened is the newest even within one timestamp tick.
    std::sort(files.begin(), files.end(), [&](const auto &left, const auto &right) {
        if ((left.second == path) != (right.second == path)) {
            return left.second == path;
        }

        return left.first != right.first ? left.first > right.first : left.second > right.second;
    });

    for (std::size_t i = kept_files; i < files.size(); ++i) {
        const auto &[modified, old] = files[i];
        os::ExclusiveFile::rotate_closed(old, modified);
    }

    return path;
}

std::size_t terminal_columns(std::string_view text) {
    std::size_t columns = 0;

    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        char32_t code = length == 1 ? lead : lead & (0x7F >> length);

        for (std::size_t j = 1; j < length && i + j < text.size(); ++j) {
            code = (code << 6) | (static_cast<unsigned char>(text[i + j]) & 0x3F);
        }

        columns += (code >= 0x1100 && code <= 0x115F) || (code >= 0x2E80 && code <= 0xA4CF) ||
                                   (code >= 0xAC00 && code <= 0xD7A3) ||
                                   (code >= 0xF900 && code <= 0xFAFF) ||
                                   (code >= 0xFE30 && code <= 0xFE4F) ||
                                   (code >= 0xFF00 && code <= 0xFF60) ||
                                   (code >= 0xFFE0 && code <= 0xFFE6) || code >= 0x20000
                           ? 2
                           : 1;
        i += length;
    }

    return columns;
}

void console_line(std::string_view text, bool live) {
    std::lock_guard lock(console);

    if (text.empty() && !live) {
        if (live_width) {
            std::cerr << '\n';
            live_width = 0;
        }

        return;
    }

    const auto width = terminal_columns(text);

    if (live_width) {
        std::cerr << '\r' << text << std::string(width < live_width ? live_width - width : 0, ' ');
    } else {
        std::cerr << text;
    }

    live_width = live ? width : 0;
    std::cerr << (live ? "" : "\n") << std::flush;
}

void console_blank() {
    std::lock_guard lock(console);

    std::cerr << (live_width ? "\n\n" : "\n") << std::flush;
    live_width = 0;
}

Json record(Level level, std::string_view component, std::string_view message, Json fields) {
    if (component.empty() || component.size() > 64 || message.size() > 4096 ||
        !fields.is_object() || fields.dump().size() > 8192) {
        throw VoyemuError("LOG_BOUNDS", "invalid native log record");
    }

    static std::atomic<std::uint64_t> sequence{};
    const auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    const auto utc = os::utc_calendar(time);
    const auto millis =
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() %
            1000;
    std::ostringstream stamp;
    stamp << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setfill('0') << std::setw(3)
          << millis << 'Z';
    const char *name = level == Level::error ? "error" : level == Level::info ? "info" : "debug";

    return {{"schemaVersion", 1},
            {"sequence", ++sequence},
            {"timestamp", stamp.str()},
            {"source", {{"kind", "host"}, {"id", "voyemu"}}},
            {"level", name},
            {"component", component},
            {"message", message},
            {"fields", std::move(fields)}};
}

bool debug_enabled() {
    const char *threshold = std::getenv("VOYEMU_LOG_LEVEL");

    return threshold &&
           (std::string_view(threshold) == "debug" || std::string_view(threshold) == "DEBUG");
}

namespace {
void emit(Level level, std::string_view component, std::string_view message, Json fields,
          std::string_view failure = {}) {
    const bool debug = debug_enabled();
    // An ordinary command shows records only with --verbose; the log file keeps every record.
    const bool human = human_output;
    const bool shown = (level != Level::debug || debug) && (!human || verbose_output);
    std::lock_guard lock(console);

    if (!shown && !journal()) {
        return;
    }

    Json entry;

    try {
        if (component.empty() || !fields.is_object()) {
            throw VoyemuError("LOG_BOUNDS", "invalid native log record");
        }

        if (!journal() && !human && local_event(component, message)) {
            local_fields(message, fields);
        } else if (command_event(component, message)) {
            fields = command_fields(message, fields);

            if (!failure.empty()) {
                fields["code"] = failure;
            }
        } else {
            component = "host";
            message = level == Level::error ? "operation.failed" : "diagnostic";
            fields = Json::object();
        }

        entry = record(level, component, message, std::move(fields));
    } catch (const std::exception &) {
        // A record that only the log file would keep never fails the operation that writes it.
        if (!shown) {
            return;
        }

        throw;
    }

    if (journal()) {
        auto line = entry.dump(-1, ' ', false, Json::error_handler_t::replace);
        line.push_back('\n');

        if (!journal()->write(line.data(), line.size())) {
            journal().reset();
        }
    }

    if (!shown) {
        return;
    }

    if (human) {
        if (live_width) {
            std::cerr << '\n';
            live_width = 0;
        }

        std::cerr << component << ": " << message;

        for (const auto &[key, value] : entry.at("fields").items()) {
            if (value.is_primitive()) {
                std::cerr << "; " << key << "=";

                if (value.is_string()) {
                    std::cerr << value.get<std::string>();
                } else {
                    std::cerr << value;
                }
            }
        }

        std::cerr << '\n';
    } else {
        std::cerr << entry.dump() << '\n';
    }
}
} // namespace

void write(Level level, std::string_view component, std::string_view message, Json fields) {
    emit(level, component, message, std::move(fields));
}

std::string diagnostic_code(const std::exception_ptr &failure) {
    try {
        std::rethrow_exception(failure);
    } catch (const VoyemuError &error) {
        if (!error.code().empty()) {
            return std::string(error.code());
        }
    } catch (const std::filesystem::filesystem_error &) {
        return "FILESYSTEM";
    } catch (const std::system_error &) {
        return "SYSTEM";
    } catch (const Json::exception &) {
        return "JSON";
    } catch (const std::exception &error) {
        // Preparation can wrap its original failure with the path of retained work.
        const auto code = message_code(error.what());

        if (among(code, {"MACHINE_PREPARATION", "ANDROID_ACCELERATION", "ANDROID_VERIFIED_BOOT",
                         "PIN_PATH", "PROCESS_STOP", "INTERRUPTED"})) {
            return std::string(code);
        }
    }

    return "INTERNAL_ERROR";
}

void command_failed(const std::exception_ptr &failure) {
    emit(Level::error, "cli", "command.failed", Json::object(), diagnostic_code(failure));
}

void try_write(Level level, std::string_view component, std::string_view message,
               Json fields) noexcept {
    try {
        write(level, component, message, std::move(fields));
    } catch (...) { /* Ignored: a cleanup path keeps its own outcome without its record. */
    }
}

void try_write(Level level, std::string_view component, std::string_view message,
               std::string_view key, const char *value) noexcept {
    try {
        write(level, component, message, {{std::string(key), value ? value : ""}});
    } catch (...) { /* Ignored: a cleanup path keeps its own outcome without its record. */
    }
}
} // namespace voyemu::logging

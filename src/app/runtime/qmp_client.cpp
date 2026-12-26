#include "qmp_client.hpp"
#include "error.hpp"
#include <set>
#include <vector>

namespace voyemu::session_detail {
namespace {
Json message(const std::string &line) {
    // Inspect decoded keys before the DOM keeps only the last occurrence.
    std::vector<std::set<std::string>> keys;
    bool duplicate = false;
    const auto check = [&](int, Json::parse_event_t event, Json &value) {
        if (event == Json::parse_event_t::object_start) {
            keys.emplace_back();
        } else if (event == Json::parse_event_t::key) {
            duplicate |= !keys.back().insert(value.get_ref<const std::string &>()).second;
        } else if (event == Json::parse_event_t::object_end) {
            keys.pop_back();
        }

        return true;
    };
    auto value = Json::parse(line, check, false);

    return !duplicate && value.is_object() ? value : Json{};
}
} // namespace

QmpClient::QmpClient(std::unique_ptr<QmpStream> stream, std::function<void()> owner)
    : stream_(std::move(stream)), verify_owner_(std::move(owner)) {
    verify_owner();

    if (!message(stream_->read_line(read_timeout_ms)).contains("QMP")) {
        throw VoyemuError("QMP_GREETING", "invalid server");
    }

    verify_owner();
    query("qmp_capabilities", nullptr, "QMP_CAPABILITIES");
}

void QmpClient::verify_owner() const {
    if (verify_owner_) {
        verify_owner_();
    }
}

Json QmpClient::query(std::string_view command, const Json &arguments, const std::string &code) {
    return exchange(command, arguments, code, code);
}

Json QmpClient::change(std::string_view command, const Json &arguments, const std::string &code) {
    verify_owner();

    return exchange(command, arguments, code, code + "_UNKNOWN");
}

Json QmpClient::exchange(std::string_view command, const Json &arguments, const std::string &code,
                         const std::string &missing) {
    const auto id = "voyemu-" + std::to_string(++sequence_);
    Json request{{"execute", command}, {"id", id}};

    if (!arguments.is_null()) {
        request["arguments"] = arguments;
    }

    const auto line = request.dump() + "\n";
    Json reply;
    try {
        // From the first write attempt even a transport failure can mean partial delivery.
        stream_->write(line, read_timeout_ms);
        reply = read_reply(command, id, missing);
    } catch (const std::exception &error) {
        if (missing == "QMP_CONT_UNKNOWN" && message_code(error.what()) != missing) {
            throw VoyemuError(missing.c_str(), error.what());
        }

        throw;
    }

    if (reply.contains("error")) {
        throw VoyemuError(code.c_str(), std::string(command) + " rejected");
    }

    return std::move(reply.at("return"));
}

Json QmpClient::read_reply(std::string_view command, const std::string &id,
                           const std::string &missing) {
    for (unsigned i = 0; i < reply_bound; ++i) {
        auto reply = message(stream_->read_line(read_timeout_ms));

        if (reply.is_null()) {
            throw VoyemuError(missing.c_str(), std::string(command) + " reply malformed");
        }

        if (!reply.contains("id") || reply.at("id") != id) {
            continue; // An event or the reply to another id.
        }

        // A matching id alone does not prove a change was refused.
        if (reply.contains("event") || reply.contains("QMP") ||
            reply.contains("error") == reply.contains("return")) {
            throw VoyemuError(missing.c_str(), std::string(command) + " reply malformed");
        }

        if (reply.contains("error")) {
            const auto &error = reply.at("error");

            if (!error.contains("class") || !error.at("class").is_string() ||
                error.at("class") == "" || !error.contains("desc") ||
                !error.at("desc").is_string()) {
                throw VoyemuError(missing.c_str(), std::string(command) + " reply malformed");
            }
        } else if (command == "cont" && reply.at("return") != Json::object()) {
            throw VoyemuError(missing.c_str(), std::string(command) + " reply malformed");
        }

        return reply;
    }

    throw VoyemuError(missing.c_str(), std::string(command) + " reply missing");
}

bool qnx_qmp_continue(QmpClient &qmp, const QnxCheckpoint &checkpoint,
                      const std::function<void(const std::string &roms)> &restore_boot_roms) {
    if (checkpoint.resume) {
        const auto migration = qmp.query("query-migrate", nullptr, "QNX_CHECKPOINT");
        const auto status = qmp.query("query-status", nullptr, "QNX_CHECKPOINT");

        if (checkpoint.external_ram && migration.value("status", std::string{"none"}) == "none") {
            if (!status.contains("running") || !status.at("running").is_boolean() ||
                status.at("running").get<bool>() ||
                status.value("status", std::string{}) != "inmigrate") {
                throw VoyemuError("QNX_CACHE_RAM", "deferred guest must remain paused");
            }

            const auto roms = qmp.query("human-monitor-command", {{"command-line", "info roms"}},
                                        "QNX_CHECKPOINT");

            if (!roms.is_string()) {
                throw VoyemuError("QNX_CHECKPOINT", "info roms reply malformed");
            }

            restore_boot_roms(roms.get<std::string>());
            qmp.change("migrate-set-parameters", {{"mode", "cpr-reboot"}}, "QNX_CHECKPOINT");
            qmp.change("migrate-set-capabilities",
                       {{"capabilities",
                         Json::array({{{"capability", "x-ignore-shared"}, {"state", true}}})}},
                       "QNX_CHECKPOINT");
            qmp.change("migrate-incoming",
                       {{"uri", "file:" + (checkpoint.directory / "vmstate.bin").string()}},
                       "QNX_CHECKPOINT");

            return false;
        }

        if (!qnx_checkpoint_migration_ready(migration, status)) {
            return false;
        }
    }

    qmp.change("cont", nullptr, "QMP_CONT");

    return true;
}

void qnx_qmp_set_paused(QmpClient &qmp, bool paused) {
    qmp.change(paused ? "stop" : "cont", nullptr, "QNX_PERSISTENCE");
    const auto status = qmp.query("query-status", nullptr, "QNX_PERSISTENCE");

    if (!status.contains("running") || !status.at("running").is_boolean() ||
        status.at("running").get<bool>() == paused) {
        throw VoyemuError("QNX_PERSISTENCE", "QMP pause state unverified");
    }

    qmp.verify_owner();
}
} // namespace voyemu::session_detail

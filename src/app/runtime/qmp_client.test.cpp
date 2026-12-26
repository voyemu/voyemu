#include "qmp_client.hpp"
#include "error.hpp"
#include "qnx_acceptance.hpp"
#include <cassert>
#include <deque>
#include <exception>
#include <iostream>
#include <string>
#include <vector>
using namespace voyemu;
using namespace voyemu::session_detail;

namespace {
// A synthetic QMP engine behind the stream every host backend provides: it answers each request
// with the lines its script returns and records the commands it received.
struct Engine {
    std::deque<std::string> output;
    std::vector<std::string> commands;
    std::function<std::vector<std::string>(const Json &request)> script;
    bool running = false;
    Json migration{{"status", "completed"}}, status = nullptr;
};

class FakeStream final : public QmpStream {
public:
    explicit FakeStream(Engine &engine) : engine_(engine) {}

    void write(const std::string &text, int) override {
        assert(!text.empty() && text.back() == '\n');
        const auto request = Json::parse(text);
        engine_.commands.push_back(request.at("execute").get<std::string>());

        for (auto &line : engine_.script(request)) {
            engine_.output.push_back(std::move(line));
        }
    }

    std::string read_line(int) override {
        if (engine_.output.empty()) {
            throw VoyemuError("IPC_TIMEOUT_UNKNOWN", "local channel deadline");
        }

        auto line = std::move(engine_.output.front());
        engine_.output.pop_front();

        return line;
    }

private:
    Engine &engine_;
};

std::string reply(const Json &request, Json result) {
    return Json{{"id", request.at("id")}, {"return", std::move(result)}}.dump();
}

// A QEMU that answers in order, emits an event before every state change and keeps its run
// state.
std::vector<std::string> qemu(Engine &engine, const Json &request) {
    const auto command = request.at("execute").get<std::string>();
    Json result = Json::object();

    if (command == "stop" || command == "cont") {
        engine.running = command == "cont";

        return {Json{{"event", engine.running ? "RESUME" : "STOP"}}.dump(), reply(request, result)};
    }

    if (command == "query-status") {
        result = engine.status.is_null() ? Json{{"running", engine.running},
                                                {"status", engine.running ? "running" : "paused"}}
                                         : engine.status;
    } else if (command == "query-migrate") {
        result = engine.migration;
    } else if (command == "human-monitor-command") {
        result = "roms";
    }

    return {reply(request, result)};
}

Engine engine() {
    Engine result;

    result.output.push_back(R"({"QMP":{"version":{"qemu":{"major":11,"minor":1,"micro":2}}}})");

    return result;
}

std::unique_ptr<QmpStream> stream(Engine &engine) {
    if (!engine.script) {
        engine.script = [&engine](const Json &request) {
            return qemu(engine, request);
        };
    }

    return std::make_unique<FakeStream>(engine);
}

std::string code(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &error) {
        const std::string text = error.what();

        return text.substr(0, text.find(':'));
    }

    return {};
}

void no_roms(const std::string &) {
    assert(false);
}

void changed_roms(const std::string &) {
    throw VoyemuError("QNX_CACHE_RAM", "actual ROM layout changed");
}
} // namespace

int main() try {
    // The handshake: a greeting, then capabilities matched by id.
    {
        auto e = engine();
        e.output.front() = R"({"greeting":{}})";
        assert(code([&] {
                   QmpClient qmp(stream(e));
               }) == "QMP_GREETING");
        assert(e.commands.empty());
    }
    {
        auto e = engine();
        e.output.front() = "not json";
        assert(code([&] {
                   QmpClient qmp(stream(e));
               }) == "QMP_GREETING");
    }
    {
        auto e = engine();
        e.script = [](const Json &request) {
            return std::vector<std::string>{
                    Json{{"id", request.at("id")},
                         {"error", {{"class", "GenericError"}, {"desc", "denied"}}}}
                            .dump()};
        };
        assert(code([&] {
                   QmpClient qmp(stream(e));
               }) == "QMP_CAPABILITIES");
    }
    {
        // A reply to another id never acknowledges the request.
        auto e = engine();
        e.script = [](const Json &) {
            return std::vector<std::string>{
                    Json{{"id", "other"}, {"return", Json::object()}}.dump()};
        };
        assert(code([&] {
                   QmpClient qmp(stream(e));
               }) == "IPC_TIMEOUT_UNKNOWN");
    }
    {
        // A reply without an id never acknowledges a request either.
        auto e = engine();
        e.script = [](const Json &) {
            return std::vector<std::string>{Json{{"return", Json::object()}}.dump()};
        };
        assert(code([&] {
                   QmpClient qmp(stream(e));
               }) == "IPC_TIMEOUT_UNKNOWN");
    }

    // Events before a reply are bounded: the reply after reply_bound other lines is missing.
    for (const unsigned events : {QmpClient::reply_bound - 1, QmpClient::reply_bound}) {
        auto e = engine();
        bool negotiated = false;
        e.script = [&](const Json &request) {
            if (!negotiated) {
                negotiated = true;

                return std::vector<std::string>{reply(request, Json::object())};
            }

            std::vector<std::string> lines(events, Json{{"event", "RESUME"}}.dump());
            lines.push_back(reply(request, Json::object()));

            return lines;
        };
        QmpClient qmp(stream(e));
        const auto result = code([&] {
            qmp.change("cont", nullptr, "QMP_CONT");
        });
        assert(result == (events < QmpClient::reply_bound ? "" : "QMP_CONT_UNKNOWN"));
        assert(code([&] {
                   e.output.clear();
                   qmp.query("query-status", nullptr, "QNX_PERSISTENCE");
               }) == (events < QmpClient::reply_bound ? "" : "QNX_PERSISTENCE"));
    }

    {
        // A malformed reply leaves a change unknown and fails a query.
        auto e = engine();
        bool negotiated = false;
        e.script = [&](const Json &request) {
            if (!negotiated) {
                negotiated = true;

                return std::vector<std::string>{reply(request, Json::object())};
            }

            return std::vector<std::string>{"[]", Json{{"id", request.at("id")}}.dump()};
        };
        QmpClient qmp(stream(e));
        assert(code([&] {
                   qmp.change("stop", nullptr, "QNX_PERSISTENCE");
               }) == "QNX_PERSISTENCE_UNKNOWN");
        e.output.clear();
        assert(code([&] {
                   e.output.push_back("[]");
                   qmp.query("query-status", nullptr, "QNX_PERSISTENCE");
               }) == "QNX_PERSISTENCE");
    }
    {
        // Every command carries its own id.
        auto e = engine();
        std::vector<Json> ids;
        e.script = [&](const Json &request) {
            ids.push_back(request.at("id"));

            return qemu(e, request);
        };
        QmpClient qmp(stream(e));
        qmp.query("query-status", nullptr, "QNX_PERSISTENCE");
        qmp.change("cont", nullptr, "QMP_CONT");
        assert(ids.size() == 3 && ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]);
    }
    {
        // The owner check runs after the connection, after the greeting and before every change.
        auto e = engine();
        unsigned checks = 0;
        QmpClient qmp(stream(e), [&] {
            ++checks;
        });
        assert(checks == 2 && e.commands == std::vector<std::string>{"qmp_capabilities"});
        qmp.query("query-status", nullptr, "QNX_PERSISTENCE");
        assert(checks == 2);
        qnx_qmp_set_paused(qmp, true);
        assert(checks == 4 && !e.running);
        // A foreign owner stops the conversation before the command reaches the engine.
        auto f = engine();
        bool foreign = false;
        QmpClient changed(stream(f), [&] {
            if (foreign) {
                throw VoyemuError("QMP_OWNER", "QMP peer is not owned QEMU");
            }
        });
        foreign = true;
        assert(code([&] {
                   qnx_qmp_continue(changed, QnxCheckpoint{}, no_roms);
               }) == "QMP_OWNER");
        assert(f.commands == std::vector<std::string>{"qmp_capabilities"} && !f.running);
    }
    {
        // Pause and continue verify the boolean run state.
        auto e = engine();
        QmpClient qmp(stream(e));
        qnx_qmp_set_paused(qmp, true);
        assert(!e.running);
        qnx_qmp_set_paused(qmp, false);
        assert(e.running);
        assert((e.commands == std::vector<std::string>{"qmp_capabilities", "stop", "query-status",
                                                       "cont", "query-status"}));

        for (const auto &status :
             {Json{{"status", "paused"}}, Json{{"running", "false"}}, Json{{"running", true}}}) {
            e.status = status;
            assert(code([&] {
                       qnx_qmp_set_paused(qmp, true);
                   }) == "QNX_PERSISTENCE");
        }

        e.status = Json{{"running", false}};
        assert(code([&] {
                   qnx_qmp_set_paused(qmp, false);
               }) == "QNX_PERSISTENCE");
        e.status = nullptr;
        e.script = [&](const Json &request) {
            return std::vector<std::string>{
                    Json{{"id", request.at("id")},
                         {"error", {{"class", "GenericError"}, {"desc", "denied"}}}}
                            .dump()};
        };
        assert(code([&] {
                   qnx_qmp_set_paused(qmp, true);
               }) == "QNX_PERSISTENCE");
    }
    {
        // A cold start continues at once; a rejected cont is QMP_CONT.
        auto e = engine();
        QmpClient qmp(stream(e));
        assert(qnx_qmp_continue(qmp, QnxCheckpoint{}, no_roms) && e.running);
        assert((e.commands == std::vector<std::string>{"qmp_capabilities", "cont"}));
        e.script = [&](const Json &request) {
            return std::vector<std::string>{
                    Json{{"id", request.at("id")},
                         {"error", {{"class", "GenericError"}, {"desc", "denied"}}}}
                            .dump()};
        };
        Json delivery{{"generation", 7}, {"status", "booting"}};
        const auto observe = [&] {
            try {
                qnx_qmp_continue(qmp, QnxCheckpoint{}, no_roms);
                delivery.erase("last_error");
            } catch (const VoyemuError &error) {
                delivery["last_error"] = error.what();
            }

            return qnx_startup_outcome(delivery, 7, false);
        };
        assert(observe() == QnxStartup::cont_rejected);
        assert(message_code(delivery.at("last_error").get<std::string>()) == "QMP_CONT");
        assert(qnx_startup_outcome(delivery, 7, true) == QnxStartup::cancelled);
        assert(qnx_startup_outcome(delivery, 6, false) == QnxStartup::generation_changed);
        const Json rejection{{"class", "GenericError"}, {"desc", "denied"}};

        for (const Json &body :
             std::vector<Json>{{{"error", nullptr}},
                               {{"error", false}},
                               {{"error", "denied"}},
                               {{"error", Json::array()}},
                               {{"error", Json::object()}},
                               {{"error", {{"desc", "denied"}}}},
                               {{"error", {{"class", "GenericError"}}}},
                               {{"error", {{"class", ""}, {"desc", "denied"}}}},
                               {{"error", {{"class", 1}, {"desc", "denied"}}}},
                               {{"error", {{"class", "GenericError"}, {"desc", nullptr}}}},
                               {{"error", rejection}, {"return", Json::object()}},
                               {{"error", rejection}, {"event", "STOP"}},
                               {{"return", nullptr}},
                               Json::object()}) {
            e.script = [body](const Json &request) {
                auto response = body;

                response["id"] = request.at("id");

                return std::vector<std::string>{response.dump()};
            };
            assert(observe() == QnxStartup::pending);
            assert(message_code(delivery.at("last_error").get<std::string>()) ==
                   "QMP_CONT_UNKNOWN");
        }

        // Build raw lines: serializing a Json object would collapse duplicate keys.
        bool ambiguous = true;

        for (const auto *fields :
             {R"("id":"other","error":{"class":"GenericError","desc":"denied"})",
              R"("error":{"class":null,"cl\u0061ss":"GenericError","desc":"denied"})",
              R"("id":"other","return":{})", R"("return":{"unexpected":true})",
              R"("return":{},"extra":[{"a":{"x":1,"\u0078":2}}])",
              R"("error":{"class":"GenericError","desc":"denied","data":[{"a":1,"\u0061":0}]})",
              R"("event":"RESUME","return":{})", R"("QMP":{},"return":{})"}) {
            e.script = [fields](const Json &request) {
                return std::vector<std::string>{"{" + std::string(fields) + R"(,"id":)" +
                                                request.at("id").dump() + "}"};
            };
            const auto before = e.commands.size();
            const auto outcome = observe();
            assert(e.commands.size() == before + 1 && e.commands.back() == "cont");
            const auto error = delivery.value("last_error", std::string{});
            const auto result = message_code(error);

            if (outcome != QnxStartup::pending || result != "QMP_CONT_UNKNOWN") {
                std::cerr << fields << ": " << (result.empty() ? "success" : result) << '\n';
                ambiguous = false;
            }
        }

        assert(ambiguous);
        // A key repeated in distinct objects is not a duplicate, including in events.
        e.script = [](const Json &request) {
            return std::vector<std::string>{R"({"event":"RESUME","data":[{"a":1},{"\u0061":2}]})",
                                            R"({"id":"other","return":{}})",
                                            reply(request, Json::object())};
        };
        assert(observe() == QnxStartup::pending && !delivery.contains("last_error"));
        e.script = [](const Json &request) {
            return std::vector<std::string>{R"({"event":"RESUME","data":[{"a":1,"\u0061":2}]})",
                                            reply(request, Json::object())};
        };
        assert(observe() == QnxStartup::pending);
        assert(message_code(delivery.at("last_error").get<std::string>()) == "QMP_CONT_UNKNOWN");
        e.output.clear();
        e.script = [](const Json &) {
            return std::vector<std::string>{};
        };
        assert(observe() == QnxStartup::pending);
        assert(message_code(delivery.at("last_error").get<std::string>()) == "QMP_CONT_UNKNOWN");
        e.script = [](const Json &) -> std::vector<std::string> {
            throw VoyemuError("IPC_WRITE_UNKNOWN", "partial write");
        };
        assert(observe() == QnxStartup::pending);
        assert(message_code(delivery.at("last_error").get<std::string>()) == "QMP_CONT_UNKNOWN");
        e.script = [](const Json &) {
            return std::vector<std::string>{"{"};
        };
        assert(observe() == QnxStartup::pending);
        e.script = [](const Json &request) {
            return std::vector<std::string>{reply(request, Json::object())};
        };
        assert(observe() == QnxStartup::pending && !delivery.contains("last_error"));
        delivery["reboot"] = {{"from_generation", 6},
                              {"to_generation", 7},
                              {"shutdown", {{"reason", "guest-reset"}}}};
        assert(qnx_startup_outcome(delivery, 6, false) == QnxStartup::generation_changed);
        assert(qnx_startup_outcome(delivery, 7, false) == QnxStartup::pending);
        delivery["status"] = "exited";
        assert(qnx_startup_outcome(delivery, 7, false) == QnxStartup::engine_exit);
        delivery["status"] = "graphics_worker_exited";
        assert(qnx_startup_outcome(delivery, 7, false) == QnxStartup::worker_exit);
    }
    {
        Json delivery{{"generation", 7},
                      {"vehicle", {{"sequence", 80}, {"source_sequence", 2}}},
                      {"presentation", {{"generation", 7}, {"after_timestamp_ns", 100}}}};
        assert(!qnx_probe_frame(delivery, 2, 100));
        assert(!qnx_probe_frame(delivery, 3, 101));
        assert(qnx_probe_frame(delivery, 2, 101));
        delivery["generation"] = 8;
        assert(!qnx_probe_frame(delivery, 2, 101));
    }
    {
        // A checkpoint continues only from a completed incoming migration.
        QnxCheckpoint checkpoint;
        checkpoint.resume = true;
        checkpoint.directory = "/checkpoint";
        auto e = engine();
        QmpClient qmp(stream(e));
        e.migration = {{"status", "active"}};
        assert(!qnx_qmp_continue(qmp, checkpoint, no_roms) && !e.running);
        e.migration = {{"status", "failed"}};
        assert(code([&] {
                   qnx_qmp_continue(qmp, checkpoint, no_roms);
               }) == "QNX_CHECKPOINT");
        e.migration = {{"status", "completed"}};
        assert(qnx_qmp_continue(qmp, checkpoint, no_roms) && e.running);
        assert((e.commands == std::vector<std::string>{"qmp_capabilities", "query-migrate",
                                                       "query-status", "query-migrate",
                                                       "query-status", "query-migrate",
                                                       "query-status", "cont"}));
        auto r = engine();
        r.script = [&](const Json &request) {
            return std::vector<std::string>{
                    Json{{"id", request.at("id")},
                         {"error", {{"class", "GenericError"}, {"desc", "denied"}}}}
                            .dump()};
        };
        bool negotiated = false;
        auto rejected = r.script;
        r.script = [&](const Json &request) {
            if (!negotiated) {
                negotiated = true;

                return std::vector<std::string>{reply(request, Json::object())};
            }

            return rejected(request);
        };
        QmpClient refused(stream(r));
        assert(code([&] {
                   qnx_qmp_continue(refused, checkpoint, no_roms);
               }) == "QNX_CHECKPOINT");
    }
    {
        // A shared-RAM checkpoint repairs the boot ROMs of the paused incoming engine, then
        // starts its cpr-reboot incoming migration from the checkpoint state.
        QnxCheckpoint checkpoint;
        checkpoint.resume = true;
        checkpoint.external_ram = true;
        checkpoint.directory = "/checkpoint";
        auto e = engine();
        std::vector<Json> arguments;
        e.script = [&](const Json &request) {
            arguments.push_back(request.value("arguments", Json{}));

            return qemu(e, request);
        };
        QmpClient qmp(stream(e));
        e.migration = {{"status", "none"}};
        e.status = {{"running", false}, {"status", "inmigrate"}};
        std::string repaired;
        const bool continued = qnx_qmp_continue(qmp, checkpoint, [&](const std::string &roms) {
            repaired = roms;
        });
        assert(!continued && repaired == "roms" && !e.running);
        assert((e.commands ==
                std::vector<std::string>{"qmp_capabilities", "query-migrate", "query-status",
                                         "human-monitor-command", "migrate-set-parameters",
                                         "migrate-set-capabilities", "migrate-incoming"}));
        assert(arguments[4] == Json({{"mode", "cpr-reboot"}}));
        assert(arguments[5].at("capabilities").at(0) ==
               Json({{"capability", "x-ignore-shared"}, {"state", true}}));
        assert(arguments[6] ==
               Json({{"uri", "file:" + (checkpoint.directory / "vmstate.bin").string()}}));

        // A running or not incoming engine is never repaired.
        for (const auto &status :
             {Json{{"running", true}, {"status", "inmigrate"}},
              Json{{"running", false}, {"status", "prelaunch"}}, Json{{"status", "inmigrate"}}}) {
            e.status = status;
            assert(code([&] {
                       qnx_qmp_continue(qmp, checkpoint, no_roms);
                   }) == "QNX_CACHE_RAM");
        }

        // A failed ROM repair starts no migration.
        e.status = {{"running", false}, {"status", "inmigrate"}};
        e.commands.clear();
        assert(code([&] {
                   qnx_qmp_continue(qmp, checkpoint, changed_roms);
               }) == "QNX_CACHE_RAM");
        assert((e.commands == std::vector<std::string>{"query-migrate", "query-status",
                                                       "human-monitor-command"}));
        // Once incoming completed, the engine continues as from any checkpoint.
        e.migration = {{"status", "completed"}};
        e.status = nullptr;
        e.commands.clear();
        assert(qnx_qmp_continue(qmp, checkpoint, no_roms) && e.running);
        assert((e.commands == std::vector<std::string>{"query-migrate", "query-status", "cont"}));
    }

    std::cout << "shared QMP client passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

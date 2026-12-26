#include "usb_drive_qmp.hpp"
#include <deque>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace voyemu;
using namespace voyemu::session_detail;
using namespace std::chrono_literals;

void require(bool condition, const std::string &message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Scenarios {
    const Json greeting = Json::parse(
            R"({"QMP":{"version":{"qemu":{"micro":0,"minor":12,"major":2},"package":""},"capabilities":[]}})");
    const Json ok{{"return", Json::object()}}, added{{"return", "OK\r\n"}}, removed{{"return", ""}},
            empty{{"return", Json::array()}}, stamp{{"seconds", 1}, {"microseconds", 0}},
            denial{{"class", "GenericError"}, {"desc", "denied"}}, rejected{{"error", denial}},
            device{{"name", usb_drive_device_id}, {"type", "child<usb-storage>"}},
            present{{"return", Json::array({device})}},
            block{{"device", usb_drive_block_id},
                  {"inserted", {{"file", "stick.img"}, {"drv", "raw"}, {"ro", false}}}},
            orphan{{"return", Json::array({block})}};

    const std::string unknown = "USB_DRIVE_UNKNOWN", refusal = "USB_DRIVE";
    const std::vector<std::string> probe{"qom-list", "query-block"},
            attach{"qom-list", "query-block", "drive_add", "device_add"},
            cleanup{"qom-list", "query-block", "drive_del", "qom-list", "query-block"};

    Json deletion(std::string id) const;
    void recovery() const;
    void rollback() const;
    void envelopes() const;
    void events() const;
};

Json Scenarios::deletion(std::string id) const {
    return {{"event", "DEVICE_DELETED"},
            {"timestamp", stamp},
            {"data", {{"device", id}, {"path", "/machine/peripheral/" + id}}}};
}

struct Stream final : QmpStream {
    bool delay = false;
    std::deque<Json> pending;
    std::vector<std::string> commands;

    void write(const std::string &line, int) override {
        const auto message = Json::parse(line);
        auto command = message.at("execute").get<std::string>();

        if (command == "human-monitor-command") {
            const auto &hmp = message.at("arguments").at("command-line");

            if (hmp == usb_drive_add_command("stick.img")) {
                command = "drive_add";
            } else {
                require(hmp == "drive_del voyemu-usb-drive", "wrong drive removal");
                command = "drive_del";
            }
        } else if (command == "device_del") {
            require(message.at("arguments").at("id") == usb_drive_device_id, "wrong removal");
        } else if (command == "device_add") {
            require(message.at("arguments") == usb_drive_device_arguments(), "wrong attachment");
        } else if (command == "qom-list") {
            require(message.at("arguments").at("path") == "/machine/peripheral", "wrong QOM path");
        }

        commands.push_back(command);
    }

    std::string read_line(int) override {
        if (pending.empty()) {
            throw VoyemuError("IPC_READ", "end of stream");
        }

        if (delay) {
            std::this_thread::sleep_for(10ms);
        }

        auto line = pending.front().is_string() ? pending.front().get<std::string>()
                                                : pending.front().dump();
        pending.pop_front();

        return line;
    }
};

// Run a fresh conversation for each attempt, retaining only the Session's port phase.
struct Port {
    const Scenarios &fixture;
    UsbPort state = UsbPort::detached;

    void run(std::optional<bool> target, std::deque<Json> messages, std::string expected,
             std::vector<std::string> commands, bool early = false) {
        const auto deadline = usb::Clock::now() + 2s;
        auto stream = std::make_unique<Stream>();
        auto &wire = *stream;
        wire.pending = std::move(messages);
        wire.pending.push_front(fixture.ok);

        if (early) {
            wire.pending.push_front(fixture.deletion(std::string(usb_drive_device_id)));
        }

        wire.pending.push_front(fixture.greeting);
        usb::UsbDriveQmp channel(std::move(stream), deadline);
        std::string result;
        try {
            result = channel.apply(state, target, "stick.img", deadline) ? "changed" : "unchanged";
        } catch (const VoyemuError &error) {
            result = error.code();
        }

        commands.insert(commands.begin(), "qmp_capabilities");
        require(result == expected && wire.commands == commands && wire.pending.empty(),
                result + " instead of " + expected + " after " + Json(wire.commands).dump());
    }
};

void Scenarios::recovery() const {
    auto linked = orphan;

    linked["return"][0]["qdev"] = usb_drive_device_id;
    Port port{*this};
    port.run(true, {empty, empty}, unknown, {"qom-list", "query-block", "drive_add"});
    port.run(true, {empty, rejected}, unknown, probe);
    port.run(std::nullopt, {empty, orphan}, "unchanged", probe);
    port.run(true, {empty, orphan, ok}, "changed", {"qom-list", "query-block", "device_add"});
    port.run(false, {rejected}, refusal, {"device_del"});
    require(port.state == UsbPort::attached, "known refusal lost attachment");
    port.run(false, {ok, deletion(std::string(usb_drive_device_id)), rejected}, unknown,
             {"device_del", "qom-list"});
    port.run(true, {present, linked}, unknown, probe);
    port.run(true, {empty, empty, added, ok}, "changed", attach);
    port.run(false, {}, unknown, {"device_del"});
    port.run(false, {empty, empty}, "unchanged", probe);
    port.run(true, {empty, empty, added}, unknown, attach);
    port.run(true, {present, linked}, "unchanged", probe);
    require(port.state == UsbPort::attached, "lost device_add reply repeated attachment");

    Port conflict{*this};
    conflict.run(true, {empty, empty, rejected}, refusal, {"qom-list", "query-block", "drive_add"});
    conflict.run(true, {empty, empty, Json{{"return", "Duplicate ID"}}, empty, orphan}, unknown,
                 {"qom-list", "query-block", "drive_add", "qom-list", "query-block"});
    conflict.run(true, {empty, orphan}, unknown, probe);
    conflict.run(false, {empty, orphan}, unknown, probe);
    conflict.run(false, {empty, empty}, "unchanged", probe);
    conflict.run(true, {empty, empty}, unknown, {"qom-list", "query-block", "drive_add"});
    auto shadow = present;
    shadow["return"][0]["type"] = "link<usb-storage>";
    conflict.run(false, {shadow}, unknown, {"qom-list"});

    for (const auto &bad : std::vector<Json>{Json{{"name", usb_drive_device_id}, {"type", "str"}},
                                             Json{{"name", "other"}}, device, nullptr}) {
        conflict.run(false, {Json{{"return", Json::array({device, bad})}}}, unknown, {"qom-list"});
    }

    for (auto key : {"file", "drv", "ro"}) {
        auto wrong = orphan;
        wrong["return"][0]["inserted"][key] = "foreign";
        conflict.run(true, {empty, wrong}, unknown, probe);
    }

    for (auto invalid : {block, Json(nullptr), Json{{"device", "other"}, {"inserted", false}}}) {
        conflict.run(false, {empty, Json{{"return", Json::array({block, invalid})}}}, unknown,
                     probe);
    }

    conflict.run(false, {empty, linked}, unknown, probe);
    conflict.run(false, {present, linked}, unknown, probe);
    conflict.run(false, {empty, orphan, removed, empty, empty}, "unchanged", cleanup);
    require(conflict.state == UsbPort::detached, "orphan was not released");
}

void Scenarios::rollback() const {
    for (auto result : {removed, rejected, Json{{"return", "busy"}}, Json(nullptr)}) {
        Port port{*this};
        std::deque<Json> messages{empty, empty, added, rejected, empty, orphan};
        auto commands = attach;
        commands.insert(commands.end(), {"qom-list", "query-block", "drive_del"});

        if (!result.is_null()) {
            messages.push_back(result);
        }

        if (result == removed) {
            messages.insert(messages.end(), {empty, empty});
            commands.insert(commands.end(), probe.begin(), probe.end());
        }

        port.run(true, messages, result == removed ? refusal : unknown, commands);

        if (result != removed) {
            require(port.state != UsbPort::detached, "unverified rollback accepted");
            port.run(false, {empty, orphan, removed, empty, orphan}, unknown, cleanup);
            port.run(false, {empty, empty}, "unchanged", probe);
        }

        require(port.state == UsbPort::detached, "verified rollback not recognized");
    }
}

void Scenarios::envelopes() const {
    auto bad_version = greeting, bad_capabilities = greeting;

    bad_version["QMP"]["version"]["qemu"]["minor"] = "12";
    bad_capabilities["QMP"]["capabilities"] = Json::array({nullptr});

    for (auto bad : std::vector<Json>{bad_version,
                                      bad_capabilities,
                                      Json::object(),
                                      {{"QMP", nullptr}},
                                      {{"QMP", Json::object()}},
                                      {{"QMP", greeting.at("QMP")}, {"return", nullptr}}}) {
        auto stream = std::make_unique<Stream>();
        stream->pending = {bad, ok};
        try {
            usb::UsbDriveQmp channel(std::move(stream), usb::Clock::now() + 2s);
            throw std::runtime_error("malformed greeting accepted");
        } catch (const VoyemuError &e) {
            require(e.code() == unknown, "malformed greeting misclassified");
        }
    }

    for (const auto &bad :
         std::vector<Json>{R"({"return":null,"return":{}})",
                           R"({"error":{"class":false,"class":"GenericError","desc":"no"}})",
                           R"({"return":)",
                           {{"error", nullptr}},
                           {{"error", false}},
                           {{"error", Json::array()}},
                           {{"error", "no"}},
                           {{"error", Json::object()}},
                           {{"error", {{"desc", "no"}}}},
                           {{"error", {{"class", "GenericError"}}}},
                           {{"error", {{"class", ""}, {"desc", "no"}}}},
                           {{"error", {{"class", 1}, {"desc", "no"}}}},
                           {{"error", {{"class", "E"}, {"desc", nullptr}}}},
                           {{"error", denial}, {"return", Json::object()}},
                           {{"event", "STOP"}, {"error", denial}},
                           {{"event", "STOP"}, {"return", Json::object()}},
                           {{"QMP", nullptr}, {"return", Json::object()}},
                           {{"event", nullptr}},
                           {{"event", "DEVICE_DELETED"}, {"timestamp", stamp}, {"data", false}},
                           {{"return", nullptr}},
                           {{"return", false}},
                           {{"return", ""}},
                           {{"return", Json::array()}},
                           {{"return", Json::object()}, {"id", 42}},
                           Json::object(),
                           Json::array()}) {
        Port port{*this};
        port.run(true, {empty, empty, added, bad}, unknown, attach);
        require(port.state == UsbPort::attaching, "malformed reply caused cleanup");
    }
}

void Scenarios::events() const {
    const auto deleted = deletion(std::string(usb_drive_device_id)), foreign = deletion("other");
    const std::vector<std::string> detach{"device_del", "qom-list", "query-block"};

    Port{*this, UsbPort::attached}.run(false, {foreign, ok}, unknown, {"device_del"}, true);
    Port{*this, UsbPort::attached}.run(false, {deleted, ok, present}, unknown,
                                       {"device_del", "qom-list"});
    Port{*this, UsbPort::attached}.run(false, {ok, deleted, present}, unknown,
                                       {"device_del", "qom-list"});
    Port{*this, UsbPort::attached}.run(false, {deleted, ok, ok}, unknown,
                                       {"device_del", "qom-list"});
    Port{*this, UsbPort::attached}.run(false, {deleted, ok, empty, orphan}, unknown, detach);
    Port{*this, UsbPort::attached}.run(false, {foreign, deleted, ok, empty, empty}, "changed",
                                       detach);
    Port{*this, UsbPort::attached}.run(false, {foreign, ok, deleted, empty, empty}, "changed",
                                       detach);
    Port{*this, UsbPort::attached}.run(false, {deleted, ok, deleted, present, empty, empty},
                                       "changed",
                                       {"device_del", "qom-list", "qom-list", "query-block"});
    auto stream = std::make_unique<Stream>();
    auto &wire = *stream;
    wire.pending = {greeting, ok, foreign, foreign, foreign, ok};
    usb::UsbDriveQmp channel(std::move(stream), usb::Clock::now() + 2s);
    try {
        channel.execute("device_del", {{"id", usb_drive_device_id}}, usb::Clock::now());
        throw std::runtime_error("write past deadline");
    } catch (const VoyemuError &error) {
        require(error.code() == unknown && wire.commands.size() == 1, "expired write");
    }

    wire.delay = true;
    try {
        channel.execute("device_del", {{"id", usb_drive_device_id}}, usb::Clock::now() + 20ms);
        throw std::runtime_error("event stream accepted a late ACK");
    } catch (const VoyemuError &error) {
        require(error.code() == unknown && !wire.pending.empty(), "unbounded read");
    }
}
} // namespace

int main() try {
    const Scenarios scenarios;

    scenarios.recovery();
    scenarios.rollback();
    scenarios.envelopes();
    scenarios.events();
    std::cout << "USB QMP recovery, ownership, rollback, envelopes, events and deadline OK\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

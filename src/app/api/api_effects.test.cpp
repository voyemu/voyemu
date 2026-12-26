#include "api.hpp"
#include "qnx_interguest_contract.hpp"
#include "session_reply.hpp"
#include <iostream>

namespace voyemu {
struct SessionPersistenceFixture {
    // Fail OFF after the stopping record but before probing ports. ON fails pin preflight.
    static void prepare(Session &session, bool powered) {
        session.android_spec_ = {{"schema", 1}};
        apply_android_network(session.android_spec_, powered);
        session.android_powered_ = powered;
        session.android_identity_mismatch_ = powered;
    }

    static void reset(Session &session) {
        session.android_spec_.clear();
        session.android_powered_ = false;
        session.android_identity_mismatch_ = false;
    }
};
} // namespace voyemu

using namespace voyemu;

int main(int argc, char **argv) try {
    if (argc != 2) {
        std::cerr << "expected private API test directory\n";

        return 1;
    }

    const auto root = std::filesystem::path(argv[1]) / ("effects-" + random_token());

    ensure_private_directory(root);
    bool passed = true;
    auto check = [&](bool ok, const std::string &what) {
        if (!ok) {
            std::cerr << what << '\n';
            passed = false;
        }
    };

    for (const std::string mode : {"binding-patch", "binding-down", "busy", "late", "off", "on"}) {
        const auto id = random_token(), owner = random_token(), foreign = random_token();
        const auto directory = root / ".local/machines/fixture/sessions" / id;
        ensure_private_directory(directory);
        Session session(directory, id);
        write_private_json(root / ".local/machines/fixture/active/fixture.json",
                           {{"session_id", id},
                            {"directory", directory.string()},
                            {"endpoint", "unused-fixture"}});
        write_private_json(directory / "automation-owner.json",
                           {{"session_id", id}, {"ownership_id", owner}});
        const bool power = mode == "off" || mode == "on";
        const bool wheel = !power && mode != "binding-patch";
        Json request{{"schema", 1},
                     {"request_id", random_token()},
                     {"profile", "fixture"},
                     {"session", {{"id", id}, {"ownership_id", owner}}}};

        if (power) {
            request["op"] = "multimedia.power";
            request["enabled"] = mode == "on";
            SessionPersistenceFixture::prepare(session, mode == "off");
            check(session.handle({{"op", "status"}}).at("network") == (mode == "off"),
                  "session did not expose Android network policy");
        } else if (wheel) {
            request["op"] = "input.wheel.press";
            request["button"] = "next";
            request["hold_ms"] = 1;
            check(session.handle({{"op", "wheel"},
                                  {"id", "previous"},
                                  {"phase", "down"},
                                  {"owner", foreign}})
                          .at("ok"),
                  mode + ": foreign hold");
        } else {
            request["op"] = "vehicle.set";
            request["values"] = {{"speed", 17}};
        }

        if (!power) {
            request["expected_revision"] = session.handle({{"op", "status"}}).at("revision");
        }

        const auto selection = directory / "machine-selection.json";
        const Json binding{{"machine", "fixture"},
                           {"seed", (root / "fixture").string()},
                           {"manifest_sha256", std::string(64, 'a')}};

        if (mode.starts_with("binding-")) {
            write_private_json(selection, binding);
        }

        unsigned calls = 0, releases = 0;
        Json delayed;
        api::Transports transport;
        transport.control = [&](const auto &, const Json &operation, int) -> Json {
            ++calls;
            check(operation.at("session_id") == id && operation.at("ownership_id") == owner &&
                          operation.at("request_id") == request.at("request_id"),
                  mode + ": wrong operation identity");

            if (operation.at("op") == "release_owner") {
                ++releases;
                check(operation.at("owner") == owner && !operation.contains("expected_revision"),
                      mode + ": wrong cleanup");

                if (mode == "binding-down") {
                    auto result = cli::session_reply(session, operation, selection);
                    check(result.at("machine") == binding.at("machine") &&
                                  result.at("machine_seed") == binding.at("seed") &&
                                  result.at("machine_manifest_sha256") ==
                                          binding.at("manifest_sha256"),
                          "cleanup binding missing");

                    return result;
                }

                return session.handle(operation);
            }

            if (mode == "busy") {
                return {{"ok", false}, {"error", "IPC_BUSY: active connection limit"}};
            }

            if (mode == "late") {
                delayed = operation;
                throw std::runtime_error("IPC_TIMEOUT_UNKNOWN: delayed DOWN");
            }

            if (power) {
                return session.handle(operation);
            }

            // Only the callback loses the selection. Admission and cleanup both verify it.
            check(std::filesystem::remove(selection), "missing fixture binding");
            const auto reply = cli::session_reply(session, operation, selection);
            write_private_json(selection, binding);
            check(reply.value("session_id", "") == id &&
                          reply.value("request_id", Json()) == request.at("request_id"),
                  mode + ": callback lost identity");

            return reply;
        };
        api::Api api(root, "unused-cli", transport);
        const auto response = api.call(request);
        const auto &error = response.at("error");
        const auto outcome = mode == "busy" || mode == "on" ? "not_started" : "unknown";
        const auto code = mode == "busy"   ? "IPC_BUSY"
                          : mode == "on"   ? "LAUNCH_SCHEMA"
                          : mode == "off"  ? "ANDROID_POWER_UNKNOWN"
                          : mode == "late" ? "IPC_TIMEOUT_UNKNOWN"
                                           : "IPC_BINDING_UNKNOWN";
        check(error.at("code") == code && error.at("outcome") == outcome &&
                      error.at("retryable") == (mode == "busy"),
              mode + ": " + error.at("code").get<std::string>() + "/" +
                      error.at("outcome").get<std::string>() + ": " + error.value("message", ""));
        api::Api reopened(root, "unused-cli", transport);

        for (const auto *key : {"request_id", "operation_id"}) {
            const auto lookup = reopened.call({{"schema", 1},
                                               {"op", "operation.get"},
                                               {"profile", "fixture"},
                                               {"request_id", random_token()},
                                               {"session", request.at("session")},
                                               {"target", {{key, response.at(key)}}}});

            if (!lookup.at("ok") || !lookup.contains("result")) {
                check(false, mode + ": operation.get by " + key + ": " +
                                     lookup.value("error", Json::object())
                                             .value("message", "missing result"));
                continue;
            }

            const auto &record = lookup.at("result");
            check(record.at("status") == "terminal" && record.at("outcome") == outcome &&
                          record.at("response") == response,
                  mode + ": terminal receipt");
        }

        check(reopened.call(request) == response && calls == 1 + releases &&
                      releases == (mode == "binding-down" || mode == "late" ? 1u : 0u),
              mode + ": replay or missing cleanup");

        if (power) {
            SessionPersistenceFixture::reset(session);
        }

        if (!calls) {
            check(false, mode + ": operation never reached the transport");
            continue; // No delayed DOWN or power record exists to inspect.
        }

        if (power) {
            if (mode == "off") {
                const auto android = read_private_json(directory / "runtime.json")
                                             .at("deliveries")
                                             .at("android");
                check(android.at("status") == "stopping" && android.at("powered") == false,
                      "OFF failed before publication");
            }
        } else if (mode == "binding-patch") {
            check(session.handle({{"op", "status"}}).at("state").at("raw_oem").at("speed") == 17,
                  "patch not applied");
        } else {
            if (mode == "late") {
                const auto late = session.handle(delayed);
                check(late.at("ok") == false &&
                              late.value("error", "").starts_with("WHEEL_CANCELLED:"),
                      "DOWN overtaken by cleanup was accepted");
                auto release = Json{{"op", "release_owner"},
                                    {"session_id", id},
                                    {"ownership_id", owner},
                                    {"owner", foreign}};
                check(session.handle(release).at("error").get<std::string>().starts_with(
                              "TEST_OWNERSHIP:"),
                      "foreign owner released");
                release["owner"] = owner;
                release["session_id"] = random_token();
                check(session.handle(release).at("error").get<std::string>().starts_with(
                              "IPC_SESSION:"),
                      "stale session accepted");
                release["session_id"] = id;
                auto next = delayed;
                next["request_id"] = random_token();
                check(session.handle(next).at("ok"), "new request blocked");
                auto old_up = delayed;
                old_up["phase"] = "up";
                check(!session.handle(old_up).at("ok").get<bool>(), "late UP released next press");
                auto cancel = release;
                cancel["request_id"] = delayed.at("request_id");
                cancel["cancel_button"] = delayed.at("id");
                check(session.handle(cancel).at("held_buttons") == 2,
                      "late cleanup released next press");
                next["phase"] = "up";
                check(session.handle(next).at("ok"), "new release blocked");
                auto other_button = next;
                other_button["id"] = "volume_up";
                other_button["request_id"] = random_token();
                other_button["phase"] = "down";
                check(session.handle(other_button).at("ok"), "other button refused");
                check(session.handle(cancel).at("held_buttons") == 2,
                      "cleanup released other button");
                check(session.handle(release).at("held_buttons") == 1,
                      "public release lost its scope");

                // Retiring the exact key must not let a stalled connection recreate a hold.
                for (unsigned i = 0; i < 65; ++i) {
                    release["request_id"] = random_token();
                    check(session.handle(release).at("ok"), "release refused");
                }

                check(session.handle(delayed).at("ok") == false, "retired DOWN accepted");
                auto other = delayed;
                other.erase("ownership_id");
                other["owner"] = foreign;
                check(session.handle(other).at("ok"), "foreign press blocked");
                other["phase"] = "up";
                check(session.handle(other).at("ok"), "foreign release blocked");
                transport.control = [&](const auto &, const Json &op, int) {
                    return session.handle(op);
                };
                request["request_id"] = random_token();
                check(api::Api(root, "unused-cli", transport).call(request).at("ok"),
                      "fresh API press blocked");
            }

            check(session.handle({{"op", "wheel"},
                                  {"id", "previous"},
                                  {"phase", "up"},
                                  {"owner", foreign}})
                                  .at("ok") &&
                          session.handle({{"op", "status"}}).at("held_buttons") == 0,
                  mode + ": wrong owner released or hold leaked");
        }
    }

    std::filesystem::remove_all(root);

    return passed ? 0 : 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

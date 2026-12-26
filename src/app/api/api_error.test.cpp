#include "api_internal.hpp"
#include <cassert>
#include <exception>
#include <iostream>
#include <system_error>
using namespace voyemu;
using voyemu::api::detail::error;

int main() try {
    const auto not_started = [](const Json &failure) {
        return failure.at("outcome") == "not_started" && failure.at("retryable") == false;
    };
    // An exception without a CODE keeps its kind and cause instead of INTERNAL_ERROR.
    const std::filesystem::filesystem_error denied(
            "resize_file", std::filesystem::path("/machines/car/qnx-ram.bin"),
            std::make_error_code(std::errc::permission_denied));
    const auto filesystem_failure = error(std::make_exception_ptr(denied));

    assert(filesystem_failure.at("code") == "FILESYSTEM" &&
           filesystem_failure.at("message") == denied.what() &&
           filesystem_failure.at("message").get<std::string>().find("qnx-ram.bin") !=
                   std::string::npos &&
           not_started(filesystem_failure));
    const std::system_error refused(std::make_error_code(std::errc::connection_refused), "connect");
    const auto system_failure = error(std::make_exception_ptr(refused));
    assert(system_failure.at("code") == "SYSTEM" &&
           system_failure.at("message") == refused.what() && not_started(system_failure));
    // Before any supervisor exchange a JSON exception reads the request shape, which the client
    // corrects; afterwards it reads a malformed response.
    Json request_failure, response_failure, dispatched_response;

    try {
        static_cast<void>(Json::parse("{"));
    } catch (const Json::exception &) {
        request_failure = error(std::current_exception());
        response_failure = error(std::current_exception(), true);
        dispatched_response = error(std::current_exception(), true, true);
    }

    assert(request_failure.at("code") == "TEST_ARGUMENT" &&
           request_failure.at("message") == "Invalid JSON request shape" &&
           not_started(request_failure));
    assert(response_failure.at("code") == "IPC_PROTOCOL" &&
           response_failure.at("message") == "Invalid JSON response shape" &&
           not_started(response_failure));
    assert(dispatched_response.at("code") == "IPC_PROTOCOL_UNKNOWN" &&
           dispatched_response.at("outcome") == "unknown" &&
           dispatched_response.at("retryable") == false);

    const auto unknown =
            error(std::make_exception_ptr(std::logic_error("vector index out of range")));
    assert(unknown.at("code") == "INTERNAL_ERROR" &&
           unknown.at("message") == "vector index out of range" && not_started(unknown));
    // After an action was dispatched, a failure without its own CODE leaves its effect unknown;
    // the failure keeps its kind and cause.
    const auto unknown_outcome = [](const Json &failure) {
        return failure.at("outcome") == "unknown" && failure.at("retryable") == false;
    };
    const auto dispatched_filesystem = error(std::make_exception_ptr(denied), true, true);
    assert(dispatched_filesystem.at("code") == "FILESYSTEM_UNKNOWN" &&
           dispatched_filesystem.at("message") == denied.what() &&
           unknown_outcome(dispatched_filesystem));
    const auto dispatched_system = error(std::make_exception_ptr(refused), true, true);
    assert(dispatched_system.at("code") == "SYSTEM_UNKNOWN" && unknown_outcome(dispatched_system));
    const auto dispatched_internal = error(
            std::make_exception_ptr(std::logic_error("vector index out of range")), true, true);
    assert(dispatched_internal.at("code") == "INTERNAL_ERROR_UNKNOWN" &&
           dispatched_internal.at("message") == "vector index out of range" &&
           unknown_outcome(dispatched_internal));
    // A failure with its own CODE keeps its classification after dispatch.
    const auto busy = error(std::make_exception_ptr(std::runtime_error("TEST_BUSY: writer active")),
                            true, true);
    assert(busy.at("code") == "TEST_BUSY" && busy.at("outcome") == "not_started");
    const auto supervisor =
            error(std::make_exception_ptr(std::runtime_error("IPC_BUSY: " + std::string(1003, 'x') +
                                                             " Bearer LEAK-secret")),
                  true);
    assert(supervisor.at("code") == "IPC_BUSY" && supervisor.at("retryable") == true &&
           supervisor.at("message").get<std::string>().size() == 1024 &&
           supervisor.dump().find("LEA") == std::string::npos);
    // An own CODE wins over the kind of the exception that carries it.
    const auto coded = error(std::make_exception_ptr(std::system_error(
            std::make_error_code(std::errc::timed_out), "CAN_TIMEOUT_UNKNOWN: read")));
    assert(coded.at("code") == "CAN_TIMEOUT_UNKNOWN" && coded.at("outcome") == "unknown" &&
           coded.at("retryable") == true && !coded.contains("details"));
    // An input fence failure and a launched selection of another machine carry their details.
    const Json stale = {{"reason", "revision"}};

    try {
        throw api::InputFenceError("TEST_INPUT_STALE", "target changed", stale);
    } catch (const std::exception &) {
        const auto fence = error(std::current_exception(), true, true);
        assert(fence.at("code") == "TEST_INPUT_STALE" &&
               fence.at("message") == "TEST_INPUT_STALE: target changed" &&
               fence.at("details") == stale);
    }

    const std::string session(32, 'a');
    const Json launched = {{"session_id", session}}, created = {{"ownership_id", "owner"}};
    // The stopped reader has only the public session ID, not the old guest/SDK credentials.
    const Json attached{{"session", {{"id", session}}}};
    const auto clipped = error(std::make_exception_ptr(std::runtime_error(
                                       "IPC_BUSY: " + std::string(1008, 'x') + session)),
                               true, false, attached);
    assert(clipped.at("message").get<std::string>().size() == 1024 &&
           clipped.dump().find("aaaaaa") == std::string::npos);
    const Json shutdown{{"error", "guest-marker"}, {"wrapper_terminal", true}};
    const Json android{{"status", "stopped"},
                       {"boot_id", session},
                       {"display_readiness_rejection",
                        {{"raw", "guest-marker"}, {"reason", "secondary_missing"}}},
                       {"interguest_network_boot_readback_failure", {{"reason", "nonce-marker"}}},
                       {"interguest_network_failure", {{"output", "sdk-marker"}}},
                       {"stage_errors", {{"vehicle", "owner-marker"}}},
                       {"last_error", session},
                       {"shutdown", shutdown}};
    const Json terminal{{"session_id", session},
                        {"stopped", true},
                        {"deliveries", {{"android", android}}},
                        {"host_recovery", {{"previous_android_shutdown", shutdown}}}};
    const auto projected = api::detail::public_snapshot(terminal, attached);
    const auto &delivery = projected.at("deliveries").at("android");
    assert(projected.dump().find("-marker") == std::string::npos &&
           delivery.at("last_error") == "[redacted]" && delivery.at("boot_id") == session &&
           delivery.at("shutdown").at("wrapper_terminal") == true &&
           delivery.at("display_readiness_rejection").at("reason") == "secondary_missing" &&
           terminal.at("deliveries").at("android") == android);
    const auto wait = api::detail::observation(terminal, "session.reachable", attached);
    assert(wait.at("ready") == false && wait.at("last_observation") == projected);

    try {
        throw api::detail::MachineIdentityError(launched, created);
    } catch (const std::exception &) {
        const auto identity = error(std::current_exception());
        const Json owned = {{"session", {{"id", session}, {"ownership_id", "owner"}}}};
        assert(identity.at("code") == "MACHINE_IDENTITY_UNKNOWN" &&
               identity.at("outcome") == "unknown" && identity.at("details") == owned);
    }

    assert(!error(std::make_exception_ptr(
                          api::detail::MachineIdentityError(Json::object(), Json::object())))
                    .contains("details"));
} catch (const std::exception &failure) {
    std::cerr << failure.what() << '\n';

    return 1;
}

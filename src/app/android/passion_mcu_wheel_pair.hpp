#pragma once
#include "model.hpp"
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <optional>
#include <string>
namespace voyemu {
inline std::optional<std::string> monza_wheel_status(const Json &receipt, const Json &expected,
                                                     bool paired = false) {
    if (!receipt.is_object() || !receipt.contains("status") || !receipt.at("status").is_string()) {
        return std::nullopt;
    }

    auto reported = receipt;
    const auto status = reported.at("status").get<std::string>();
    reported.erase("status");

    if (paired && reported.contains("receiver_started_ns")) {
        const auto &time = reported.at("receiver_started_ns");

        if ((status != "oem_callback_returned" && status != "outcome_unknown") ||
            !time.is_number_integer() ||
            (time.is_number_unsigned() &&
             time.get<std::uint64_t>() > std::uint64_t(std::numeric_limits<std::int64_t>::max()))) {
            return std::nullopt;
        }

        reported.erase("receiver_started_ns");
    } else if (paired && status == "oem_callback_returned") {
        return std::nullopt;
    }

    if (reported == expected && receipt.at("service_pid").is_number_integer() &&
        receipt.at("service_uid").is_number_integer() && receipt.at("area").is_number_integer() &&
        receipt.at("service_started_ms").is_number_integer() &&
        receipt.at("event_sequence").is_number_integer() &&
        receipt.at("press_sequence").is_number_integer() &&
        receipt.at("property").is_number_integer() &&
        (status == "oem_callback_returned" || status == "oem_unavailable" ||
         status == "phase_mismatch" || status == "press_not_held" || status == "outcome_unknown")) {
        return status;
    }

    return std::nullopt;
}

inline bool monza_wheel_pair_matches(const Json &receipt, const Json &down, const Json &up,
                                     int hold_ms) {
    if (!receipt.is_object() || receipt.size() != 5 || !receipt.contains("down") ||
        !receipt.contains("up") || !receipt.contains("hold_ms") ||
        !receipt.at("hold_ms").is_number_integer() || receipt.at("hold_ms") != hold_ms ||
        !receipt.contains("elapsed_ns") || !receipt.contains("interrupted") ||
        !receipt.at("interrupted").is_boolean() ||
        !monza_wheel_status(receipt.at("down"), down, true) ||
        !monza_wheel_status(receipt.at("up"), up, true)) {
        return false;
    }

    const auto &first = receipt.at("down");
    const auto &last = receipt.at("up");
    const auto &elapsed = receipt.at("elapsed_ns");

    if (!first.contains("receiver_started_ns") || !last.contains("receiver_started_ns")) {
        return elapsed.is_null();
    }

    const auto start = first.at("receiver_started_ns").get<std::int64_t>();
    const auto end = last.at("receiver_started_ns").get<std::int64_t>();
    const auto duration = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(start);

    return duration <= std::uint64_t(std::numeric_limits<std::int64_t>::max()) &&
           elapsed.is_number_integer() && elapsed >= 0 && elapsed == duration &&
           (receipt.at("interrupted") == true || duration >= std::uint64_t(hold_ms) * 1000000);
}

inline Json recover_monza_wheel_pair(const Json &down, const Json &up, int hold_ms,
                                     const std::function<Json()> &read,
                                     const std::function<void()> &pause) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt != 0) {
            pause();
        }

        try {
            auto receipt = read();

            if (monza_wheel_pair_matches(receipt, down, up, hold_ms)) {
                return receipt;
            }
        } catch (const std::exception &) {
            // Ignored: an unavailable read cannot grant permission to resubmit the pair.
        }
    }

    return nullptr;
}
} // namespace voyemu

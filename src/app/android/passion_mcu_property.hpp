#pragma once
#include "android_reboot.hpp"
#include "check.hpp"
#include "model.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <stdexcept>
namespace voyemu {
inline constexpr Check passion_mcu_need{"PASSION_MCU"};

inline Json passion_mcu_fields(bool with_tpms) {
    return with_tpms ? Json::array({"soc", "tpms"}) : Json::array({"soc"});
}

inline Json passion_mcu_capability(bool with_tpms = false) {
    Json capability = {
            {"schema", with_tpms ? 2 : 1},
            {"authority", "com.voyemu.passion.mcu"},
            {"supported_fields", passion_mcu_fields(with_tpms)},
            {"property", 0x0500001d},
            {"area", 0},
            {"type", "Float"},
            {"factory_dex_sha256",
             "bf28b1b80de564392575335b29c59f62fc383bc74001eee3e3b1dbd59459733d"},
            {"manifest_sha256", "d202150ee9301eded31efb9f28645af1dd9c9988875905bc07becc655e2fea85"},
            {"full_wire_verified", false}};

    if (with_tpms) {
        capability["tpms"] = {{"property", 0x09000001}, {"area", 0}, {"type", "String"}};
    }

    return capability;
}

// windows selects the Windows host, which refuses the partial projection.
inline bool passion_mcu_available(const Json &android, bool windows = os::host_windows) {
    if (!android.contains("mcu_property_adapter")) {
        return false;
    }

    if (windows) {
        throw VoyemuError("PASSION_MCU", "Windows partial projection is unsupported");
    }

    const auto &capability = android.at("mcu_property_adapter");
    passion_mcu_need(android.at("api") == 30 && (capability == passion_mcu_capability() ||
                                                 capability == passion_mcu_capability(true)),
                     "exact prepared partial vehicle capability required");

    return true;
}

inline bool passion_mcu_has_tpms(const Json &android) {
    return android.contains("mcu_property_adapter") &&
           android.at("mcu_property_adapter").value("schema", 0) == 2;
}

inline constexpr std::array<std::string_view, 4> passion_mcu_corners{"FL", "FR", "RL", "RR"};

inline std::string passion_mcu_tire_field(std::string_view corner) {
    return "TpmsService.Notify_f_TPMSFunMsg.TPMSFunMsg.FUN_TirePressureAll.TirePressure_" +
           std::string(corner);
}

inline bool passion_mcu_valid_pressure(const Json &value) {
    return value.is_number_integer() && (value == 255 || (value >= 0 && value <= 70));
}

inline Json passion_mcu_tire_pressures(const Json &state) {
    Json pressures = Json::object();

    for (const auto corner : passion_mcu_corners) {
        const auto &pressure = state.at("raw_oem").at(passion_mcu_tire_field(corner));
        passion_mcu_need(passion_mcu_valid_pressure(pressure), "invalid raw TPMS pressure");
        pressures[corner] = pressure;
    }

    return pressures;
}

inline Json passion_mcu_tire_readback(const Json &pressures) {
    Json values = Json::object();

    for (const auto corner : passion_mcu_corners) {
        const auto &pressure = pressures.at(corner);
        values[corner] = pressure == 255 ? Json(nullptr) : Json(pressure.get<int>() / 10.0);
    }

    return {{"TirePressure", values}};
}

// The provider takes the charge concept as soc in whole percent: the SOC signal of the Passion
// catalogue in 0.1 % rounds to the nearest percent.
inline Json passion_mcu_projection(const Json &state, const std::string &boot,
                                   bool with_tpms = false) {
    validate_state(state);
    passion_mcu_need(android_boot_id_valid(boot), "actual boot required");
    const auto charge = concept_value(state, VehicleConcept::charge);

    if (!charge) {
        throw VoyemuError("PASSION_MCU", "charge concept required");
    }

    Json projection = {{"schema", with_tpms ? 2 : 1},
                       {"boot", boot},
                       {"sequence", state.at("sequence")},
                       {"soc", *charge},
                       {"source_sha256", sha256_bytes(state.dump())}};

    if (with_tpms) {
        projection["tire_pressure"] = passion_mcu_tire_pressures(state);
    }

    return projection;
}

inline bool passion_mcu_status(const Json &receipt, const std::string &boot,
                               bool with_tpms = false) {
    try {
        if (!receipt.is_object() || !android_boot_id_valid(boot) ||
            receipt.at("schema") != (with_tpms ? 2 : 1) ||
            !receipt.at("schema").is_number_integer() || receipt.at("boot") != boot ||
            receipt.at("service_uid") != 1000 || !receipt.at("service_uid").is_number_integer() ||
            !receipt.at("service_pid").is_number_integer() ||
            receipt.at("service_pid").get<std::int64_t>() <= 0 ||
            receipt.at("full_wire_verified") != false ||
            receipt.at("visible_effect_verified") != false ||
            receipt.at("supported_fields") != passion_mcu_fields(with_tpms)) {
            return false;
        }

        if (receipt.at("status") == "not-ready") {
            return receipt.size() == 8;
        }

        if (receipt.at("status") != "snapshot_published" ||
            receipt.size() != (with_tpms ? 18 : 16) ||
            !receipt.at("sequence").is_number_integer() ||
            receipt.at("sequence").get<std::uint64_t>() < 1 ||
            receipt.at("sequence").get<std::uint64_t>() > UINT32_MAX ||
            !receipt.at("soc").is_number_integer() || receipt.at("soc").get<std::int64_t>() < 0 ||
            receipt.at("soc").get<std::int64_t>() > 100 ||
            !receipt.at("callback_returned").is_boolean() || receipt.at("property") != 0x0500001d ||
            !receipt.at("property").is_number_integer() || receipt.at("area") != 0 ||
            !receipt.at("area").is_number_integer() || receipt.at("type") != "Float") {
            return false;
        }

        const auto sha = receipt.at("source_sha256").get<std::string>();

        if (!sha256_text(sha)) {
            return false;
        }

        if (with_tpms) {
            const auto &status = receipt.at("tpms_status");
            const auto &readback = receipt.at("tpms_readback");

            if (status == "available") {
                if (!readback.is_object() || readback.size() != 1 ||
                    !readback.at("TirePressure").is_object() ||
                    readback.at("TirePressure").size() != passion_mcu_corners.size()) {
                    return false;
                }

                for (const auto corner : passion_mcu_corners) {
                    const auto &pressure = readback.at("TirePressure").at(corner);

                    if (!pressure.is_null() &&
                        (!pressure.is_number() || !std::isfinite(pressure.get<double>()) ||
                         pressure < 0.0 || pressure > 7.0)) {
                        return false;
                    }
                }
            } else if (!readback.is_null() ||
                       (status != "unobserved_oem_config" && status != "missing_oem_config" &&
                        status != "unexpected_oem_config")) {
                return false;
            }
        }

        return receipt.at("snapshot_readback").is_number() &&
               std::isfinite(receipt.at("snapshot_readback").get<double>()) &&
               receipt.at("snapshot_readback").get<double>() == receipt.at("soc").get<double>();
    } catch (...) {
        return false;
    }
}

inline bool passion_mcu_receipt_matches(const Json &receipt, const Json &state,
                                        const std::string &boot, bool with_tpms = false) {
    try {
        const auto input = passion_mcu_projection(state, boot, with_tpms);

        return passion_mcu_status(receipt, boot, with_tpms) &&
               receipt.at("status") == "snapshot_published" &&
               receipt.at("sequence") == input.at("sequence") &&
               receipt.at("soc") == input.at("soc") &&
               receipt.at("source_sha256") == input.at("source_sha256") &&
               (!with_tpms || receipt.at("tpms_status") != "available" ||
                receipt.at("tpms_readback") ==
                        passion_mcu_tire_readback(input.at("tire_pressure")));
    } catch (...) {
        return false;
    }
}

inline std::vector<std::string> passion_mcu_call(const Json *input = nullptr,
                                                 bool with_tpms = false) {
    with_tpms = input ? input->at("schema") == 2 : with_tpms;
    std::vector<std::string> args{"content",
                                  "call",
                                  "--uri",
                                  "content://com.voyemu.passion.mcu",
                                  "--method",
                                  input ? (with_tpms ? "submit_tpms" : "submit")
                                        : (with_tpms ? "status_tpms" : "status")};

    if (input) {
        passion_mcu_need(input->is_object() && input->size() == (with_tpms ? 6 : 5) &&
                                 input->at("schema") == (with_tpms ? 2 : 1),
                         "exact projection required");

        for (const auto &value : std::vector<std::string>{
                     "schema:i:" + input->at("schema").dump(),
                     "boot:s:" + input->at("boot").get<std::string>(),
                     "sequence:l:" + input->at("sequence").dump(),
                     "soc:i:" + input->at("soc").dump(),
                     "source_sha256:s:" + input->at("source_sha256").get<std::string>()}) {
            args.push_back("--extra");
            args.push_back(value);
        }

        if (with_tpms) {
            const auto &pressures = input->at("tire_pressure");
            passion_mcu_need(pressures.is_object() &&
                                     pressures.size() == passion_mcu_corners.size(),
                             "four TPMS pressures required");

            constexpr std::array<std::string_view, 4> extras = {
                    "pressure_fl:i:", "pressure_fr:i:", "pressure_rl:i:", "pressure_rr:i:"};

            for (std::size_t i = 0; i < passion_mcu_corners.size(); ++i) {
                const auto &pressure = pressures.at(passion_mcu_corners[i]);
                passion_mcu_need(passion_mcu_valid_pressure(pressure), "invalid TPMS pressure");
                args.push_back("--extra");
                args.push_back(std::string(extras[i]) + pressure.dump());
            }
        }
    }

    return args;
}

inline std::int64_t passion_mcu_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

inline bool passion_mcu_delivery_current(const Json &value, const std::string &boot,
                                         std::uint32_t sequence, std::int64_t now) {
    try {
        return value.at("projection_acknowledged") == true &&
               value.at("status") == "partial_snapshot_published" && value.at("boot") == boot &&
               value.at("sequence") == sequence &&
               value.at("verified_steady_ms").is_number_integer() &&
               value.at("verified_steady_ms").get<std::int64_t>() >= 0 &&
               now >= value.at("verified_steady_ms").get<std::int64_t>() &&
               now - value.at("verified_steady_ms").get<std::int64_t>() < 4000;
    } catch (...) {
        return false;
    }
}

inline void passion_mcu_expire(Json &android, const std::string &boot, std::uint32_t sequence,
                               std::int64_t now, bool with_tpms = false) {
    if (passion_mcu_delivery_current(android.value("vehicle", Json::object()), boot, sequence,
                                     now)) {
        return;
    }

    android["vehicle"] = {{"status", "publication_unverified"},
                          {"supported_fields", passion_mcu_fields(with_tpms)},
                          {"projection_acknowledged", false},
                          {"guest_acknowledged", false},
                          {"full_wire_verified", false},
                          {"visible_effect_verified", false}};

    if (android.value("status", std::string{}) == "presentation_ready") {
        android["status"] = "awaiting_mcu_projection";
    }

    android["guest_acknowledged"] = false;
}

// Every bounded host Android stage rechecks the actual provider incarnation; no source patch is
// needed for recovery.
inline Json passion_mcu_deliver(const std::string &boot, const std::function<Json()> &current,
                                const std::function<void(std::uint32_t)> &advance,
                                const std::function<Json(const std::vector<std::string> &)> &call,
                                bool with_tpms = false) {
    auto receipt = call(passion_mcu_call(nullptr, with_tpms));

    passion_mcu_need(passion_mcu_status(receipt, boot, with_tpms),
                     "invalid retained partial publication");
    auto state = current();

    if (!passion_mcu_receipt_matches(receipt, state, boot, with_tpms)) {
        if (receipt.at("status") == "snapshot_published" &&
            receipt.at("sequence") >= state.at("sequence")) {
            advance(receipt.at("sequence").get<std::uint32_t>());
            state = current();
        }

        const auto input = passion_mcu_projection(state, boot, with_tpms);
        try {
            receipt = call(passion_mcu_call(&input));
        } catch (const std::exception &) {
            receipt = call(passion_mcu_call(nullptr, with_tpms));
        }
    }

    const auto input = passion_mcu_projection(state, boot, with_tpms);
    passion_mcu_need(passion_mcu_receipt_matches(receipt, state, boot, with_tpms),
                     "exact partial snapshot readback required");

    Json delivery = {{"status", "partial_snapshot_published"},
                     {"sequence", state.at("sequence")},
                     {"source", "canonical manual MCU model"},
                     {"supported_fields", passion_mcu_fields(with_tpms)},
                     {"soc", input.at("soc")},
                     {"source_sha256", input.at("source_sha256")},
                     {"boot", boot},
                     {"service_pid", receipt.at("service_pid")},
                     {"verified_steady_ms", passion_mcu_now_ms()},
                     {"maximum_age_ms", 4000},
                     {"projection_acknowledged", true},
                     {"guest_acknowledged", false},
                     {"callback_returned", receipt.at("callback_returned")},
                     {"client_delivery_verified", false},
                     {"visible_effect_verified", false},
                     {"full_wire_verified", false},
                     {"transport", "original Monza IProperty with protected publication readback"}};

    if (with_tpms) {
        delivery["tpms_status"] = receipt.at("tpms_status");
        delivery["tpms_readback"] = receipt.at("tpms_readback");
    }

    return delivery;
}
} // namespace voyemu

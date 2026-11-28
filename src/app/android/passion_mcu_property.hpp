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

enum class PassionMcuSchema {
    charge = 1,
    tyres = 2,
    vehicle = 3
};

inline Json passion_mcu_fields(PassionMcuSchema schema) {
    auto fields = Json::array({"soc"});

    if (schema >= PassionMcuSchema::tyres) {
        fields.push_back("tpms");
    }

    if (schema == PassionMcuSchema::vehicle) {
        fields.push_back("usage_mode");
    }

    return fields;
}

inline Json passion_mcu_capability(PassionMcuSchema schema = PassionMcuSchema::charge,
                                   bool wheel_pair = false) {
    Json capability = {
            {"schema", static_cast<int>(schema)},
            {"authority", "com.voyemu.passion.mcu"},
            {"supported_fields", passion_mcu_fields(schema)},
            {"property", 0x0500001d},
            {"area", 0},
            {"type", "Float"},
            {"factory_dex_sha256",
             "bf28b1b80de564392575335b29c59f62fc383bc74001eee3e3b1dbd59459733d"},
            {"manifest_sha256", "d202150ee9301eded31efb9f28645af1dd9c9988875905bc07becc655e2fea85"},
            {"full_wire_verified", false}};

    if (schema >= PassionMcuSchema::tyres) {
        capability["tpms"] = {{"property", 0x09000001}, {"area", 0}, {"type", "String"}};
    }

    if (schema == PassionMcuSchema::vehicle) {
        capability["usage_mode"] = {{"property", 0x0900003f}, {"area", 0}, {"type", "Integer"}};
        capability["wheel"] = {{"passenger_home", 0x17000001}, {"ok", 0x07000016}};

        if (wheel_pair) {
            capability["wheel_pair"] = true;
        }
    }

    return capability;
}

inline PassionMcuSchema passion_mcu_read_schema(const Json &value) {
    passion_mcu_need(value.is_number_integer() && value >= 1 && value <= 3,
                     "unsupported partial vehicle schema");

    return static_cast<PassionMcuSchema>(value.get<int>());
}

inline PassionMcuSchema passion_mcu_schema(const Json &android) {
    if (!android.contains("mcu_property_adapter")) {
        return PassionMcuSchema::charge;
    }

    const auto &capability = android.at("mcu_property_adapter");
    passion_mcu_need(capability.contains("schema"), "prepared partial vehicle schema required");

    return passion_mcu_read_schema(capability.at("schema"));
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
    passion_mcu_need(android.at("api") == 30 &&
                             capability ==
                                     passion_mcu_capability(passion_mcu_schema(android),
                                                            capability.value("wheel_pair", false)),
                     "exact prepared partial vehicle capability required");

    return true;
}

inline bool passion_mcu_has_tpms(const Json &android) {
    return passion_mcu_schema(android) >= PassionMcuSchema::tyres;
}

inline int passion_mcu_wheel_property(std::string_view button) {
    if (button == "passenger_home") {
        return 0x17000001;
    }

    return button == "ok" ? 0x07000016 : 0;
}

inline bool passion_mcu_wheel_route(const Json &android, std::string_view button) {
    return passion_mcu_schema(android) == PassionMcuSchema::vehicle &&
           passion_mcu_wheel_property(button) != 0;
}

inline bool passion_mcu_wheel_pair(const Json &android, std::string_view button) {
    return passion_mcu_wheel_route(android, button) &&
           android.at("mcu_property_adapter").value("wheel_pair", false);
}

inline constexpr auto passion_mcu_usage_field =
        "VI_MN_VehicleModeManager.NotifyCycle_f_usageMode_VMM.VI_enum_UsageModes";

inline bool passion_mcu_valid_usage_mode(const Json &value) {
    return value.is_number_integer() && value >= 0 && value <= 4;
}

inline Json passion_mcu_usage_mode(const Json &state) {
    const auto &mode = state.at("raw_oem").at(passion_mcu_usage_field);

    passion_mcu_need(passion_mcu_valid_usage_mode(mode), "invalid raw usage mode");

    return mode;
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
                                   PassionMcuSchema schema = PassionMcuSchema::charge) {
    validate_state(state);
    passion_mcu_need(android_boot_id_valid(boot), "actual boot required");
    const auto charge = concept_value(state, VehicleConcept::charge);

    if (!charge) {
        throw VoyemuError("PASSION_MCU", "charge concept required");
    }

    Json projection = {{"schema", static_cast<int>(schema)},
                       {"boot", boot},
                       {"sequence", state.at("sequence")},
                       {"soc", *charge},
                       {"source_sha256", sha256_bytes(state.dump())}};

    if (schema >= PassionMcuSchema::tyres) {
        projection["tire_pressure"] = passion_mcu_tire_pressures(state);
    }

    if (schema == PassionMcuSchema::vehicle) {
        projection["usage_mode"] = passion_mcu_usage_mode(state);
    }

    return projection;
}

inline bool passion_mcu_status(const Json &receipt, const std::string &boot,
                               PassionMcuSchema schema = PassionMcuSchema::charge) {
    try {
        if (!receipt.is_object() || !android_boot_id_valid(boot) ||
            receipt.at("schema") != (static_cast<int>(schema)) ||
            !receipt.at("schema").is_number_integer() || receipt.at("boot") != boot ||
            receipt.at("service_uid") != 1000 || !receipt.at("service_uid").is_number_integer() ||
            !receipt.at("service_pid").is_number_integer() ||
            receipt.at("service_pid").get<std::int64_t>() <= 0 ||
            receipt.at("service_pid").get<std::int64_t>() > INT32_MAX ||
            receipt.at("full_wire_verified") != false ||
            receipt.at("visible_effect_verified") != false ||
            receipt.at("supported_fields") != passion_mcu_fields(schema)) {
            return false;
        }

        const bool vehicle = schema == PassionMcuSchema::vehicle;

        if (vehicle &&
            (!receipt.at("service_started_ms").is_number_integer() ||
             receipt.at("service_started_ms").get<std::int64_t>() <= 0 ||
             !receipt.at("wheel_sequence").is_number_integer() ||
             receipt.at("wheel_sequence") < 0 || receipt.at("wheel_sequence") > UINT32_MAX ||
             !receipt.at("wheel_idle").is_boolean())) {
            return false;
        }

        if (receipt.at("status") == "not-ready") {
            return receipt.size() == (vehicle ? 11 : 8);
        }

        if (receipt.at("status") != "snapshot_published" ||
            receipt.size() != (vehicle ? 25 : (schema == PassionMcuSchema::tyres ? 18 : 16)) ||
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

        if (schema >= PassionMcuSchema::tyres) {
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

        if (schema == PassionMcuSchema::vehicle) {
            const auto &status = receipt.at("usage_mode_status");
            const auto &readback = receipt.at("usage_mode_readback");
            const auto &callback = receipt.at("usage_mode_callback_returned");
            const auto &outcome = receipt.at("usage_mode_callback_status");

            if (!callback.is_boolean() || callback != (outcome == "returned") ||
                (outcome != "returned" && outcome != "pending" && outcome != "outcome_unknown") ||
                (status == "available"
                         ? !passion_mcu_valid_usage_mode(readback)
                         : (!readback.is_null() || outcome != "pending" ||
                            (status != "unobserved_oem_config" && status != "missing_oem_config" &&
                             status != "unexpected_oem_config")))) {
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
                                        const std::string &boot,
                                        PassionMcuSchema schema = PassionMcuSchema::charge) {
    try {
        const auto input = passion_mcu_projection(state, boot, schema);

        return passion_mcu_status(receipt, boot, schema) &&
               receipt.at("status") == "snapshot_published" &&
               receipt.at("sequence") == input.at("sequence") &&
               receipt.at("soc") == input.at("soc") &&
               receipt.at("source_sha256") == input.at("source_sha256") &&
               (schema < PassionMcuSchema::tyres || receipt.at("tpms_status") != "available" ||
                receipt.at("tpms_readback") ==
                        passion_mcu_tire_readback(input.at("tire_pressure"))) &&
               (schema != PassionMcuSchema::vehicle ||
                receipt.at("usage_mode_status") != "available" ||
                receipt.at("usage_mode_readback") == input.at("usage_mode"));
    } catch (...) {
        return false;
    }
}

inline std::vector<std::string> passion_mcu_call(const Json *input = nullptr,
                                                 PassionMcuSchema schema = PassionMcuSchema::charge,
                                                 const Json *receiver = nullptr) {
    if (input) {
        schema = passion_mcu_read_schema(input->at("schema"));
    }

    const auto suffix = schema == PassionMcuSchema::vehicle ? "_vehicle"
                        : schema == PassionMcuSchema::tyres ? "_tpms"
                                                            : "";
    std::vector<std::string> args{"content",  "call",
                                  "--uri",    "content://com.voyemu.passion.mcu",
                                  "--method", std::string(input ? "submit" : "status") + suffix};

    if (input) {
        passion_mcu_need(input->is_object() &&
                                 input->size() ==
                                         (schema == PassionMcuSchema::vehicle
                                                  ? 7
                                                  : (schema == PassionMcuSchema::tyres ? 6 : 5)) &&
                                 input->at("schema") == (static_cast<int>(schema)),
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

        if (schema >= PassionMcuSchema::tyres) {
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

        if (schema == PassionMcuSchema::vehicle) {
            const auto &mode = input->at("usage_mode");
            passion_mcu_need(passion_mcu_valid_usage_mode(mode), "invalid raw usage mode");
            args.push_back("--extra");
            args.push_back("usage_mode:i:" + mode.dump());
            passion_mcu_need(receiver && passion_mcu_status(*receiver,
                                                            input->at("boot").get<std::string>(),
                                                            PassionMcuSchema::vehicle),
                             "current process required for usage-mode submission");
            args.push_back("--extra");
            args.push_back("service_pid:i:" + receiver->at("service_pid").dump());
            args.push_back("--extra");
            args.push_back("service_started_ms:l:" + receiver->at("service_started_ms").dump());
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
                               std::int64_t now,
                               PassionMcuSchema schema = PassionMcuSchema::charge) {
    if (passion_mcu_delivery_current(android.value("vehicle", Json::object()), boot, sequence,
                                     now)) {
        return;
    }

    android["vehicle"] = {
            {"status", "publication_unverified"}, {"supported_fields", passion_mcu_fields(schema)},
            {"projection_acknowledged", false},   {"guest_acknowledged", false},
            {"full_wire_verified", false},        {"visible_effect_verified", false}};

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
                                PassionMcuSchema schema = PassionMcuSchema::charge) {
    auto receipt = call(passion_mcu_call(nullptr, schema));

    passion_mcu_need(passion_mcu_status(receipt, boot, schema),
                     "invalid retained partial publication");
    auto state = current();

    if (!passion_mcu_receipt_matches(receipt, state, boot, schema)) {
        if (receipt.at("status") == "snapshot_published" &&
            receipt.at("sequence") >= state.at("sequence")) {
            advance(receipt.at("sequence").get<std::uint32_t>());
            state = current();
        }

        const auto input = passion_mcu_projection(state, boot, schema);
        try {
            receipt = call(passion_mcu_call(&input, schema, &receipt));
        } catch (const std::exception &) {
            receipt = call(passion_mcu_call(nullptr, schema));
        }
    }

    const auto input = passion_mcu_projection(state, boot, schema);
    passion_mcu_need(passion_mcu_receipt_matches(receipt, state, boot, schema),
                     "exact partial snapshot readback required");

    Json delivery = {{"status", "partial_snapshot_published"},
                     {"sequence", state.at("sequence")},
                     {"source", "canonical manual MCU model"},
                     {"supported_fields", passion_mcu_fields(schema)},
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

    if (schema >= PassionMcuSchema::tyres) {
        delivery["tpms_status"] = receipt.at("tpms_status");
        delivery["tpms_readback"] = receipt.at("tpms_readback");
    }

    if (schema == PassionMcuSchema::vehicle) {
        delivery["service_started_ms"] = receipt.at("service_started_ms");
        delivery["wheel_sequence"] = receipt.at("wheel_sequence");
        delivery["wheel_idle"] = receipt.at("wheel_idle");
        delivery["usage_mode_status"] = receipt.at("usage_mode_status");
        delivery["usage_mode_readback"] = receipt.at("usage_mode_readback");
        delivery["usage_mode_callback_returned"] = receipt.at("usage_mode_callback_returned");
        delivery["usage_mode_callback_status"] = receipt.at("usage_mode_callback_status");
    }

    return delivery;
}
} // namespace voyemu

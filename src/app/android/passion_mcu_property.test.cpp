#include "passion_mcu_property.hpp"
#include "os/platform.hpp"
#include "passion_mcu_wheel_pair.hpp"
#include <cassert>
#include <exception>
#include <iostream>
using namespace voyemu;
constexpr char boot[] = "12345678-1234-1234-1234-123456789abc";

template <class F> void rejects(F f) {
    bool bad = false;

    try {
        f();
    } catch (...) {
        bad = true;
    }

    assert(bad);
}

Json receipt(const Json &state, bool callback = true) {
    const auto p = passion_mcu_projection(state, boot);

    return {{"schema", 1},
            {"boot", boot},
            {"service_uid", 1000},
            {"service_pid", 123},
            {"full_wire_verified", false},
            {"visible_effect_verified", false},
            {"supported_fields", Json::array({"soc"})},
            {"status", "snapshot_published"},
            {"sequence", p.at("sequence")},
            {"soc", p.at("soc")},
            {"source_sha256", p.at("source_sha256")},
            {"callback_returned", callback},
            {"property", 0x0500001d},
            {"area", 0},
            {"type", "Float"},
            {"snapshot_readback", p.at("soc")}};
}

Json notready() {
    return {{"schema", 1},
            {"boot", boot},
            {"service_uid", 1000},
            {"service_pid", 123},
            {"full_wire_verified", false},
            {"visible_effect_verified", false},
            {"supported_fields", Json::array({"soc"})},
            {"status", "not-ready"}};
}

// The SOC signal of the Passion catalogue in 0.1 %.
static Json charge(int percent) {
    return concept_patch(VehicleCatalog::passion, VehicleConcept::charge, percent);
}

static void wheel_pair_recovery() {
    const Json down = {{"boot", boot},
                       {"button", "passenger_home"},
                       {"phase", "down"},
                       {"event_sequence", 10u},
                       {"press_sequence", 10u},
                       {"service_pid", 42},
                       {"service_started_ms", 50},
                       {"service_uid", 1000},
                       {"property", 0x17000001},
                       {"area", 0}};
    auto up = down;

    up.update({{"phase", "up"}, {"event_sequence", 11u}});
    auto completed_down = down, completed_up = up;
    completed_down.update(
            {{"status", "oem_callback_returned"}, {"receiver_started_ns", 100000000}});
    completed_up.update({{"status", "oem_callback_returned"}, {"receiver_started_ns", 250000000}});
    const Json completed = {{"down", completed_down},
                            {"up", completed_up},
                            {"hold_ms", 150},
                            {"elapsed_ns", 150000000},
                            {"interrupted", false}};
    auto stale = completed;
    stale["down"]["service_pid"] = 40;
    auto too_short = completed;
    too_short["up"]["receiver_started_ns"] = 249000000;
    too_short["elapsed_ns"] = 149000000;
    assert(!monza_wheel_pair_matches(stale, down, up, 150));
    assert(!monza_wheel_pair_matches(too_short, down, up, 150));
    too_short["interrupted"] = true;
    assert(monza_wheel_pair_matches(too_short, down, up, 150));

    int reads = 0, pauses = 0;
    const auto recovered = recover_monza_wheel_pair(
            down, up, 150,
            [&] {
                ++reads;

                if (reads == 1) {
                    throw std::runtime_error("ADB disconnected after executing the pair");
                }

                return reads == 2 ? stale : completed;
            },
            [&] {
                ++pauses;
            });
    assert(recovered == completed && reads == 3 && pauses == 2);

    reads = 0;
    pauses = 0;
    const auto absent = recover_monza_wheel_pair(
            down, up, 150,
            [&] {
                ++reads;

                return Json::object();
            },
            [&] {
                ++pauses;
            });
    assert(absent.is_null() && reads == 3 && pauses == 2);
}

int main() try {
#ifndef NDEBUG
    wheel_pair_recovery();
    const auto soc = concept_field(VehicleCatalog::passion, VehicleConcept::charge);
    auto state = apply_patch(initial_state(VehicleCatalog::passion), charge(23));
    auto p = passion_mcu_projection(state, boot);
    assert(state.at("raw_oem").at(soc) == 230);
    // A charge between whole percent rounds to the nearest percent.
    assert(passion_mcu_projection(apply_patch(state, Json{{soc, 236}}), boot).at("soc") == 24);
    assert(p.at("soc") == 23 && p.size() == 5 &&
           p.at("source_sha256") == sha256_bytes(state.dump()));
    assert(!p.contains("target"));
    const Json pressures = {{"FL", 0}, {"FR", 27}, {"RL", 70}, {"RR", 255}};
    auto extended = p;
    extended["schema"] = 2;
    extended["tire_pressure"] = pressures;
    const auto args = passion_mcu_call(&extended);
    assert(std::find(args.begin(), args.end(), "submit_tpms") != args.end());
    assert(std::find(args.begin(), args.end(), "pressure_fl:i:0") != args.end());
    assert(std::find(args.begin(), args.end(), "pressure_fr:i:27") != args.end());
    assert(std::find(args.begin(), args.end(), "pressure_rl:i:70") != args.end());
    assert(std::find(args.begin(), args.end(), "pressure_rr:i:255") != args.end());
    const std::string pressure_field =
            "TpmsService.Notify_f_TPMSFunMsg.TPMSFunMsg.FUN_TirePressureAll.TirePressure_";
    const auto tpms_state = apply_patch(state, {{pressure_field + "FL", 0},
                                                {pressure_field + "FR", 27},
                                                {pressure_field + "RL", 70},
                                                {pressure_field + "RR", 255}});
    assert(passion_mcu_projection(tpms_state, boot, PassionMcuSchema::tyres).at("tire_pressure") ==
           pressures);
    rejects([&] {
        passion_mcu_projection(apply_patch(state, {{pressure_field + "FR", 71}}), boot,
                               PassionMcuSchema::tyres);
    });
    auto tpms_receipt = receipt(tpms_state);
    tpms_receipt["schema"] = 2;
    tpms_receipt["supported_fields"] = Json::array({"soc", "tpms"});
    tpms_receipt["tpms_status"] = "available";
    tpms_receipt["tpms_readback"] = {
            {"TirePressure", {{"FL", 0.0}, {"FR", 2.7}, {"RL", 7.0}, {"RR", nullptr}}}};
    assert(passion_mcu_receipt_matches(tpms_receipt, tpms_state, boot, PassionMcuSchema::tyres));
    assert(!passion_mcu_receipt_matches(tpms_receipt, tpms_state, boot));
    auto swapped = tpms_receipt;
    std::swap(swapped["tpms_readback"]["TirePressure"]["RL"],
              swapped["tpms_readback"]["TirePressure"]["RR"]);
    assert(!passion_mcu_receipt_matches(swapped, tpms_state, boot, PassionMcuSchema::tyres));
    tpms_receipt["tpms_status"] = "missing_oem_config";
    assert(!passion_mcu_receipt_matches(tpms_receipt, tpms_state, boot, PassionMcuSchema::tyres));
    tpms_receipt["tpms_readback"] = nullptr;
    assert(passion_mcu_receipt_matches(tpms_receipt, tpms_state, boot, PassionMcuSchema::tyres));
    auto with_usage = extended;
    with_usage["schema"] = 3;
    with_usage["usage_mode"] = 4;
    auto vehicle_ready = notready();
    vehicle_ready["schema"] = 3;
    vehicle_ready["supported_fields"] = Json::array({"soc", "tpms", "usage_mode"});
    vehicle_ready["service_started_ms"] = 5123;
    vehicle_ready["wheel_sequence"] = 24;
    vehicle_ready["wheel_idle"] = true;
    const auto usage_args = passion_mcu_call(&with_usage, PassionMcuSchema::vehicle,
                                             &vehicle_ready);
    assert(std::find(usage_args.begin(), usage_args.end(), "submit_vehicle") != usage_args.end());
    assert(std::find(usage_args.begin(), usage_args.end(), "usage_mode:i:4") != usage_args.end());
    assert(std::find(usage_args.begin(), usage_args.end(), "service_pid:i:123") !=
           usage_args.end());
    assert(std::find(usage_args.begin(), usage_args.end(), "service_started_ms:l:5123") !=
           usage_args.end());
    rejects([&] {
        (void)passion_mcu_call(&with_usage);
    });

    constexpr auto usage_field =
            "VI_MN_VehicleModeManager.NotifyCycle_f_usageMode_VMM.VI_enum_UsageModes";
    const auto parked = apply_patch(tpms_state, {{usage_field, 4}});
    assert(passion_mcu_projection(parked, boot, PassionMcuSchema::vehicle).at("usage_mode") == 4);
    rejects([&] {
        passion_mcu_projection(apply_patch(tpms_state, {{usage_field, 5}}), boot,
                               PassionMcuSchema::vehicle);
    });
    auto usage_receipt = receipt(parked);
    usage_receipt["schema"] = 3;
    usage_receipt["service_started_ms"] = 1234;
    usage_receipt["wheel_sequence"] = 24;
    usage_receipt["wheel_idle"] = true;
    usage_receipt["supported_fields"] = Json::array({"soc", "tpms", "usage_mode"});
    usage_receipt["tpms_status"] = "missing_oem_config";
    usage_receipt["tpms_readback"] = nullptr;
    usage_receipt["usage_mode_status"] = "available";
    usage_receipt["usage_mode_readback"] = 4;
    usage_receipt["usage_mode_callback_returned"] = true;
    usage_receipt["usage_mode_callback_status"] = "returned";
    assert(passion_mcu_receipt_matches(usage_receipt, parked, boot, PassionMcuSchema::vehicle));
    usage_receipt["usage_mode_readback"] = 0;
    assert(!passion_mcu_receipt_matches(usage_receipt, parked, boot, PassionMcuSchema::vehicle));
    usage_receipt["usage_mode_status"] = "missing_oem_config";
    usage_receipt["usage_mode_readback"] = nullptr;
    assert(!passion_mcu_receipt_matches(usage_receipt, parked, boot, PassionMcuSchema::vehicle));
    usage_receipt["usage_mode_callback_returned"] = false;
    usage_receipt["usage_mode_callback_status"] = "pending";
    assert(passion_mcu_receipt_matches(usage_receipt, parked, boot, PassionMcuSchema::vehicle));
    auto missing = state;
    missing["raw_oem"].erase(soc);
    rejects([&] {
        passion_mcu_projection(missing, boot);
    });
    rejects([&] {
        passion_mcu_projection(state, "unknown");
    });
    assert(passion_mcu_status(notready(), boot));
    auto r = receipt(state, false);
    assert(passion_mcu_receipt_matches(r, state, boot));

    for (const auto &patch : std::vector<Json>{
                 Json{{"schema", 1.0}}, Json{{"sequence", 2.0}},
                 Json{{"boot", "22345678-1234-1234-1234-123456789abc"}}, Json{{"service_uid", 0}},
                 Json{{"service_pid", 0}},
                 Json{{"supported_fields", Json::array({"soc", "target"})}},
                 Json{{"full_wire_verified", true}}, Json{{"visible_effect_verified", true}},
                 Json{{"soc", 61}}, Json{{"source_sha256", std::string(64, 'b')}},
                 Json{{"callback_returned", "true"}}, Json{{"property", 0x05000007}},
                 Json{{"area", 1}}, Json{{"type", "Integer"}}, Json{{"snapshot_readback", -1}}}) {
        auto bad = r;
        bad.update(patch);
        assert(!passion_mcu_receipt_matches(bad, state, boot));
    }

    auto changed = apply_patch(state, charge(61));
    assert(!passion_mcu_receipt_matches(r, changed, boot));
    assert(passion_mcu_receipt_matches(receipt(changed), changed, boot));
    int calls = 0;
    auto result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [](std::uint32_t) {
                assert(false);
            },
            [&](const auto &args) {
                ++calls;
                assert(args[0] == "content" && args[3] == "content://com.voyemu.passion.mcu");

                return calls == 1 ? notready() : receipt(state, false);
            });
    assert(calls == 2 && result.at("projection_acknowledged") == true &&
           result.at("guest_acknowledged") == false && result.at("callback_returned") == false &&
           result.at("full_wire_verified") == false);
    calls = 0;
    result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [](std::uint32_t) {
                assert(false);
            },
            [&](const auto &) -> Json {
                if (++calls == 1) {
                    return notready();
                }

                if (calls == 2) {
                    throw std::runtime_error("late transport reply");
                }

                return receipt(state);
            });
    assert(calls == 3 && result.at("sequence") == state.at("sequence"));
    auto retained = state;
    retained["sequence"] = 9;
    retained["raw_oem"][soc] = 990;
    calls = 0;
    result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [&](std::uint32_t floor) {
                assert(floor == 9);
                state["sequence"] = floor + 1;
            },
            [&](const auto &) {
                return ++calls == 1 ? receipt(retained) : receipt(state);
            });
    assert(state.at("sequence") == 10 && state.at("raw_oem").at(soc) == 230 &&
           result.at("soc") == 23);
    auto old = state;
    calls = 0;
    result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [](std::uint32_t) {
                assert(false);
            },
            [&](const auto &) {
                if (++calls == 1) {
                    return notready();
                }

                state = apply_patch(state, charge(61));

                return receipt(old);
            });
    assert(result.at("sequence") == old.at("sequence") &&
           result.at("sequence") != state.at("sequence"));
    rejects([&] {
        passion_mcu_deliver(
                boot,
                [&] {
                    return state;
                },
                [](std::uint32_t) {},
                [&](const auto &) {
                    return receipt(old);
                });
    });
    // Sameboot Monza restart with unchanged host sequence must be observed and republished.
    auto unchanged = state;
    calls = 0;
    result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [](std::uint32_t) {
                assert(false);
            },
            [&](const auto &args) {
                ++calls;
                auto observed = calls == 1 ? notready() : receipt(state);
                observed["service_pid"] = 456;

                if (calls == 2) {
                    assert(args.at(5) == "submit");
                }

                return observed;
            });
    assert(calls == 2 && result.at("service_pid") == 456 && state == unchanged);
    calls = 0;
    auto healthy = receipt(state);
    healthy["service_pid"] = 457;
    result = passion_mcu_deliver(
            boot,
            [&] {
                return state;
            },
            [](std::uint32_t) {
                assert(false);
            },
            [&](const auto &args) {
                ++calls;
                assert(args.at(5) == "status");

                return healthy;
            });
    assert(calls == 1 && result.at("service_pid") == 457);
    rejects([&] {
        passion_mcu_deliver(
                boot,
                [&] {
                    return state;
                },
                [](std::uint32_t) {
                    assert(false);
                },
                [&](const auto &) {
                    return notready();
                });
    });
    result["verified_steady_ms"] = 100;
    auto seq = state.at("sequence").get<std::uint32_t>();
    assert(passion_mcu_delivery_current(result, boot, seq, 4099));
    assert(!passion_mcu_delivery_current(result, boot, seq, 4100));
    assert(!passion_mcu_delivery_current(result, boot, seq, 99));
    assert(!passion_mcu_delivery_current(result, boot, seq + 1, 101));
    Json observed = {
            {"status", "presentation_ready"}, {"guest_acknowledged", false}, {"vehicle", result}};
    passion_mcu_expire(observed, boot, seq, 4100);
    assert(observed.at("status") == "awaiting_mcu_projection" &&
           observed.at("vehicle").at("projection_acknowledged") == false &&
           observed.at("guest_acknowledged") == false);
    assert(!passion_mcu_capability().contains("helper_dex_sha256"));
    Json android = {{"api", 30}, {"mcu_property_adapter", passion_mcu_capability()}};

    // Windows refuses the partial projection even for the exact prepared capability.
    if (voyemu::os::host_windows) {
        rejects([&] {
            passion_mcu_available(android);
        });
    } else {
        assert(passion_mcu_available(android));
    }

    android["mcu_property_adapter"]["supported_fields"].push_back("target");
    rejects([&] {
        passion_mcu_available(android);
    });
    std::cout
            << "PASS full-model partial SOC projection, typed submit, exact generation/readback, retained floor, late reply and no full ACK\n";
#else
    throw std::runtime_error("assertions required");
#endif
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

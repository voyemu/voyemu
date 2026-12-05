#include "qnx_runtime_layout.hpp"
#include "profile_catalog.hpp"
#include "qnx_passion_smem.hpp"
#include "qnx_sa8155_osm.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace voyemu;

template <class F> static void rejects(F f) {
    bool rejected = false;

    try {
        f();
    } catch (const std::exception &) {
        rejected = true;
    }

    assert(rejected);
}

// The code of the error that refuses the metadata of a machine, or empty when it is accepted.
static std::string layout_error(std::string_view profile, const Json &metadata) {
    try {
        qnx_portable_layout(profile, metadata);
    } catch (const VoyemuError &error) {
        return std::string(error.code());
    }

    return {};
}

int main() try {
    // Synthetic profile ids: the hardware adapter of the metadata selects every layout decision.
    constexpr std::string_view passion_profile = "test-passion",
                               qinggan09_profile = "test-qinggan09",
                               qinggan11_profile = "test-qinggan11",
                               scoped_profile = "test-qinggan11-scoped";
    const auto passion = qnx_runtime_layout("passion-11-russian-20260403-2.1.4.80");

    // The bare adapter layout is the machine of the first guest build: fifteen images and no RAM
    // window. The window images are roles of a machine that its own metadata selects below.
    assert(passion.memory_mib == 11713 && passion.images.size() == 15 &&
           passion.loaders.size() == 16 && passion.projection.is_null() &&
           passion.profile.empty() && passion.windows.empty() &&
           std::none_of(passion.images.begin(), passion.images.end(), [](const auto &image) {
               return image == "wonce.img" || image == "apss-hm.img";
           }));
    assert(qnx_ram_window_arguments(passion, [](const std::string &name) {
               return "/m/qnx/" + name;
           }).empty());

    // The vehicle gateway contract is a pinned machine part, never loaded into guest memory.
    assert(std::find(passion.images.begin(), passion.images.end(), "someip-gateway.json") !=
                   passion.images.end() &&
           std::none_of(passion.loaders.begin(), passion.loaders.end(), [&](const auto &loader) {
               return loader.first == "someip-gateway.json";
           }));

    // A machine that carries the WONCE image maps it where TrustZone publishes the SMEM target
    // info pointer in TCSR; the window is mapped, never loaded.
    Json derived = {{"hardware_adapter", "passion-11-russian-20260403-2.1.4.80"},
                    {"images", {{"wonce.img", Json::object()}}}};
    const auto wonce = qnx_runtime_layout(passion_profile, derived);
    assert(wonce.images.size() == 16 && wonce.images.back() == "wonce.img" &&
           wonce.originals == passion.originals && wonce.loaders == passion.loaders &&
           wonce.windows == std::vector<QnxRamWindow>({{"wonce.img", "0x1f00000", 0x100000}}) &&
           qnx_passion_wonce_addr == 0x1f00000 && qnx_passion_wonce_bytes == 0x100000);
    assert(qnx_ram_window_arguments(wonce,
                                    [](const std::string &name) {
                                        return "/m/qnx/" + name;
                                    }) ==
           std::vector<std::string>({"-device", "voyemu-ram-window,file=/m/qnx/wonce.img,"
                                                "size=0x100000,addr=0x1f00000,share=off"}));
    // A source build that derived the OSM tables from the imported TrustZone image carries that
    // image role too; the layout then names the original and maps the APSS_HM window.
    derived["images"]["apss-hm.img"] = Json::object();
    const auto osm = qnx_runtime_layout(passion_profile, derived);
    assert(osm.originals.back() == "tz.mbn" &&
           osm.originals.size() == passion.originals.size() + 1 && osm.images.size() == 17 &&
           osm.images.back() == "apss-hm.img" && osm.windows.size() == 2 &&
           osm.windows.back() == QnxRamWindow({"apss-hm.img", "0x17800000", 0xd00000}) &&
           qnx_sa8155_apss_hm_address == 0x17800000 && qnx_sa8155_apss_hm_bytes == 0xd00000);
    assert(qnx_ram_window_arguments(osm,
                                    [](const std::string &name) {
                                        return "/m/qnx/" + name;
                                    }) ==
           std::vector<std::string>({"-device",
                                     "voyemu-ram-window,file=/m/qnx/wonce.img,size=0x100000,"
                                     "addr=0x1f00000,share=off",
                                     "-device",
                                     "voyemu-ram-window,file=/m/qnx/apss-hm.img,size=0xd00000,"
                                     "addr=0x17800000,share=off"}));
    // Each window follows its own image: the OSM tables without the WONCE image map APSS_HM only.
    derived["images"].erase("wonce.img");
    const auto tables = qnx_runtime_layout(passion_profile, derived);
    assert(tables.images.size() == 16 && tables.images.back() == "apss-hm.img" &&
           tables.originals.back() == "tz.mbn" &&
           tables.windows == std::vector<QnxRamWindow>({{"apss-hm.img", "0x17800000", 0xd00000}}));
    assert(qnx_runtime_layout("free-09-chinese-20260106-6.0.3").windows.empty());
    derived["hardware_adapter"] = "free-09-chinese-20260106-6.0.3";
    assert(qnx_runtime_layout(qinggan09_profile, derived).windows.empty());
    const auto profiles = std::filesystem::path(__FILE__)
                                  .parent_path()
                                  .parent_path()
                                  .parent_path()
                                  .parent_path() /
                          "profiles";
    unsigned definitions = 0;

    // Each bundled cluster profile declares exactly the originals of its adapter layout; a draft
    // that names no adapter only pins its images.
    for (const auto &name : embedded_profile_names()) {
        const auto file = profiles / name / "profile-qnx.json";

        if (!std::filesystem::is_regular_file(file)) {
            continue;
        }

        std::ifstream input(file);
        const auto definition = Json::parse(input);

        if (!definition.contains("hardware_adapter")) {
            assert(definition.at("status") == "incomplete" && !definition.at("originals").empty());

            for (const auto &item : definition.at("originals")) {
                assert(item.at("sha256").get<std::string>().size() == 64);
            }

            continue;
        }

        const auto declared = qnx_profile_originals(definition);

        assert(definition.at("originals").size() == declared.size());

        for (const auto &original : declared) {
            const auto &item = definition.at("originals").at(original);
            assert(item.at("file") == original &&
                   item.at("sha256").get<std::string>().size() == 64);
        }

        ++definitions;
    }

    assert(definitions > 0);

    Json passion_metadata = {{"guest_arch", "aarch64"}, {"images", Json::object()}};
    qnx_runtime_metadata(passion_metadata, passion);
    assert(passion_metadata.at("hardware_adapter") == passion.adapter);

    for (const auto &image : passion.images) {
        passion_metadata["images"][image] = {
                {"file", "qnx/" + image}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    }

    // The machine of the first guest build validates with its fifteen images and maps no window.
    const auto passion_portable = qnx_portable_layout(passion_profile, passion_metadata);
    assert(passion_portable.loaders == passion.loaders &&
           passion_portable.images == passion.images && passion_portable.windows.empty() &&
           passion_portable.profile == passion_profile);
    // Each later guest build adds its window image; a present one is validated and mapped, an
    // absent one neither expected nor mapped.
    auto wonce_metadata = passion_metadata;
    wonce_metadata["images"]["wonce.img"] = {
            {"file", "qnx/wonce.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    const auto wonce_portable = qnx_portable_layout(passion_profile, wonce_metadata);
    assert(wonce_portable.images.size() == 16 && wonce_portable.images.back() == "wonce.img" &&
           wonce_portable.loaders == passion.loaders &&
           wonce_portable.originals == passion.originals &&
           wonce_portable.windows ==
                   std::vector<QnxRamWindow>({{"wonce.img", "0x1f00000", 0x100000}}));
    auto osm_metadata = wonce_metadata;
    osm_metadata["images"]["apss-hm.img"] = {
            {"file", "qnx/apss-hm.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    const auto osm_portable = qnx_portable_layout(passion_profile, osm_metadata);
    assert(osm_portable.images.size() == 17 && osm_portable.originals.back() == "tz.mbn" &&
           osm_portable.loaders == passion.loaders &&
           osm_portable.windows ==
                   std::vector<QnxRamWindow>({{"wonce.img", "0x1f00000", 0x100000},
                                              {"apss-hm.img", "0x17800000", 0xd00000}}));
    osm_metadata["images"].erase("wonce.img");
    const auto tables_portable = qnx_portable_layout(passion_profile, osm_metadata);
    assert(tables_portable.images.size() == 16 && tables_portable.images.back() == "apss-hm.img" &&
           tables_portable.windows ==
                   std::vector<QnxRamWindow>({{"apss-hm.img", "0x17800000", 0xd00000}}));
    // A present window image is held to the same fixed descriptor as every other role.
    const Json descriptor{
            {"file", "qnx/wonce.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    std::vector<Json> malformed;
    auto without = [](Json item, const char *key) {
        item.erase(key);

        return item;
    };
    malformed.push_back(without(descriptor, "sha256"));
    auto item = descriptor;
    item["file"] = "qnx/other.img";
    malformed.push_back(item);
    item = descriptor;
    item["bytes"] = 1.5;
    malformed.push_back(item);
    item = descriptor;
    item["bytes"] = 0;
    malformed.push_back(item);
    item = descriptor;
    item["sha256"] = "a";
    malformed.push_back(item);

    for (const auto &bad_image : malformed) {
        auto bad = passion_metadata;
        bad["images"]["wonce.img"] = bad_image;
        rejects([&] {
            qnx_portable_layout(passion_profile, bad);
        });
    }

    // A window image never stands in for a required role, and no unknown role is accepted next
    // to the window images: the set of roles stays exact.
    auto swapped = passion_metadata;
    swapped["images"].erase("early-l2.bin");
    swapped["images"]["wonce.img"] = {
            {"file", "qnx/wonce.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    rejects([&] {
        qnx_portable_layout(passion_profile, swapped);
    });
    auto unknown = osm_metadata;
    unknown["images"]["other.img"] = {
            {"file", "qnx/other.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    rejects([&] {
        qnx_portable_layout(passion_profile, unknown);
    });
    swapped = wonce_metadata;
    swapped["images"].erase("hyp-hvf.img");
    swapped["images"]["apss-hm.img"] = {
            {"file", "qnx/apss-hm.img"}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    rejects([&] {
        qnx_portable_layout(passion_profile, swapped);
    });
    assert(qnx_portable_layout(qinggan09_profile, passion_metadata).adapter == passion.adapter);
    assert(layout_error(passion_profile, Json::object()) == "MACHINE_OUTDATED");
    Json passion_launch;
    qnx_runtime_launch_metadata(passion_launch, passion_portable);
    assert(passion_launch.at("profile") == std::string(passion_profile) &&
           passion_launch.at("hardware_adapter") == passion.adapter);
    // The Passion cluster receives no vehicle fields, so its layout takes no MCU projection.
    auto topics = passion_metadata;
    topics["mcu_projection"] =
            qnx_mcu_projection(qnx_adapter("free-11-chinese-20260731-7.3.1").adapter);
    rejects([&] {
        qnx_portable_layout(passion_profile, topics);
    });

    auto passion_network = passion_metadata;
    passion_network["interguest_network"] = qnx_passion_interguest_contract();
    assert(qnx_runtime_layout(passion_profile, passion_network).interguest_network ==
           qnx_passion_interguest_contract());
    // The Passion machine carries the same tap-ram contract through its portable metadata.
    Json passion_forwarded;
    qnx_runtime_metadata(passion_forwarded, qnx_portable_layout(passion_profile, passion_network));
    assert(passion_forwarded.at("interguest_network") == qnx_passion_interguest_contract());
    const auto gateway_file = std::filesystem::temp_directory_path() / "qnx/someip-gateway.json";
    const auto gateway_pin = std::string(64, 'a');
    const auto network_layout = qnx_portable_layout(passion_profile, passion_network);
    Json network_launch = {
            {"pins", Json::array({{{"path", gateway_file.string()}, {"sha256", gateway_pin}}})}};
    qnx_runtime_launch_metadata(network_launch, network_layout);
    assert((network_launch.value("someip_gateway", Json{}) ==
            Json{{"file", gateway_file.string()}, {"sha256", gateway_pin}}));
    // A networked Passion launch must not start without its pinned contract.
    Json incomplete_launch = {{"pins", Json::array()}};
    rejects([&] {
        qnx_runtime_launch_metadata(incomplete_launch, network_layout);
    });
    passion_network["interguest_network"]["address"] = "10.0.2.2";
    rejects([&] {
        qnx_runtime_layout(passion_profile, passion_network);
    });

    for (const auto &image : passion.images) {
        auto bad = passion_metadata;
        bad["images"].erase(image);
        rejects([&] {
            qnx_portable_layout(passion_profile, bad);
        });
    }

    auto extra = passion_metadata;
    extra["mcu_projection"] = Json::object();
    rejects([&] {
        qnx_portable_layout(passion_profile, extra);
    });
    extra = passion_metadata;
    extra["memory_mib"] = 8192;
    rejects([&] {
        qnx_portable_layout(passion_profile, extra);
    });
    assert(passion.loaders[13].second == "0x27c000000" &&
           passion.loaders[14].second == "0x2bc000000" &&
           passion.loaders[15].second == "0x2fc000000");
    const auto a9 = qnx_runtime_layout("free-09-chinese-20260106-6.0.3");
    assert(a9.memory_mib == 8192 && a9.originals.size() == 4 && a9.images.size() == 8 &&
           a9.loaders.size() == 7 && a9.projection.is_null());
    assert((a9.loaders == std::vector<std::pair<std::string, std::string>>{
                                  {"smem.bin", "0x86000000"},
                                  {"host-native-lzo.bin", "0x90000000"},
                                  {"ifs2-native.img", "0xa0000000"},
                                  {"ifs2-native.img", "0xb0000000"},
                                  {"qnx-ifs2-restore.bin", "0x8a000000"},
                                  {"synthetic-gpt.bin", "0x8c000000"},
                                  {"sysla-gpt-ramdisk-v3.img", "0xC0000000"}}));
    Json metadata = {{"guest_arch", "aarch64"}, {"images", Json::object()}}, old = metadata;
    qnx_runtime_metadata(metadata, a9);
    // Every machine names its adapter, qinggan09 included.
    assert(metadata.size() == old.size() + 1 && metadata.at("hardware_adapter") == a9.adapter);
    auto network = metadata;
    network["interguest_network"] = qnx_interguest_contract();
    const auto connected = qnx_runtime_layout(qinggan09_profile, network);
    assert(connected.interguest_network == qnx_interguest_contract());
    Json forwarded;
    qnx_runtime_metadata(forwarded, connected);
    assert(forwarded.at("interguest_network") == network.at("interguest_network"));

    for (const auto &image : connected.images) {
        network["images"][image] = {
                {"file", "qnx/" + image}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    }

    assert(qnx_portable_layout(qinggan09_profile, network).interguest_network ==
           qnx_interguest_contract());

    for (const auto *key :
         {"schema", "transport", "address", "peer_address", "prefix", "qconn_port"}) {
        auto bad = network;
        bad["interguest_network"].erase(key);
        rejects([&] {
            qnx_portable_layout(qinggan09_profile, bad);
        });
    }

    auto redirected = network;
    redirected["interguest_network"]["address"] = "10.0.2.2";
    rejects([&] {
        qnx_portable_layout(qinggan09_profile, redirected);
    });
    auto persisted = network;
    persisted["persistence"] = {{"schema", 1},
                                {"system_image", "sysla-gpt-ramdisk-v3.img"},
                                {"userdata_image", "userdata-qnx6.img"}};
    persisted["images"]["userdata-qnx6.img"] = {{"file", "qnx/userdata-qnx6.img"},
                                                {"bytes", 33554432},
                                                {"sha256", std::string(64, 'a')}};
    const auto persistent_layout = qnx_portable_layout(qinggan09_profile, persisted);
    assert(persistent_layout.images.size() == 9 && !persistent_layout.persistence.is_null());
    auto missing_userdata = persisted;
    missing_userdata["images"].erase("userdata-qnx6.img");
    rejects([&] {
        qnx_portable_layout(qinggan09_profile, missing_userdata);
    });
    auto renamed_userdata = persisted;
    renamed_userdata["persistence"]["userdata_image"] = "other.img";
    rejects([&] {
        qnx_portable_layout(qinggan09_profile, renamed_userdata);
    });
    Json persistent_metadata;
    qnx_runtime_metadata(persistent_metadata, persistent_layout);
    assert(persistent_metadata.at("persistence") == persisted.at("persistence"));
    auto fractional_network = network;
    fractional_network["interguest_network"]["prefix"] = 24.0;
    rejects([&] {
        qnx_portable_layout(qinggan09_profile, fractional_network);
    });
    Json portable_scoped = {{"guest_arch", "aarch64"}, {"images", Json::object()}};
    const auto layout_scoped = qnx_runtime_layout("free-11-chinese-20250710-6.11.1");
    qnx_runtime_metadata(portable_scoped, layout_scoped);
    portable_scoped["interguest_network"] = qnx_interguest_contract();
    portable_scoped["simulated_initial_native_state"] = qnx_qinggan11_simulated_initial_state(
            Json{{"eps_calibrationFlag", 1}}, "free-11-chinese-20250710-6.11.1");

    for (const auto &image : layout_scoped.images) {
        portable_scoped["images"][image] = {
                {"file", "qnx/" + image}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    }

    const auto accepted_scoped = qnx_portable_layout(scoped_profile, portable_scoped);
    assert(accepted_scoped.images.size() == 10 &&
           accepted_scoped.projection.at("projected_fields") ==
                   qnx_adapter("free-11-chinese-20250710-6.11.1").mcu_projected_fields &&
           accepted_scoped.projection.at("unsupported_fields") ==
                   736 - qnx_adapter("free-11-chinese-20250710-6.11.1").mcu_projected_fields);

    // The nested state that names another qinggan11 adapter differs from the machine.
    for (const auto &other : qnx_adapter_registry) {
        if (other.name != accepted_scoped.adapter &&
            other.platform == QnxGuestPlatform::qinggan11) {
            auto mixed = portable_scoped;
            mixed["simulated_initial_native_state"]["hardware_adapter"] = other.name;
            assert(layout_error(scoped_profile, mixed) == "QNX_LAYOUT");
        }
    }

    // A machine that names no adapter of this launcher is prepared again: an unknown id, an id that
    // launchers up to beta6 recorded, a module set key and an absent id alike.
    for (const auto *unknown : {"sa8155-unknown", "sa8155-qinggan09", "sa8155-qinggan11-731",
                                "sa8155-passion-21480", "qinggan11", "free-11-chinese-20260731"}) {
        auto foreign = portable_scoped;
        foreign["hardware_adapter"] = unknown;
        assert(layout_error(scoped_profile, foreign) == "MACHINE_OUTDATED");
    }

    auto absent = portable_scoped;
    absent.erase("hardware_adapter");
    assert(layout_error(scoped_profile, absent) == "MACHINE_OUTDATED");

    // A machine of an earlier guest build with a smaller projected field count is rebuilt.
    auto earlier_scope = portable_scoped;
    earlier_scope["mcu_projection"]["projected_fields"] = 493;
    earlier_scope["mcu_projection"]["unsupported_fields"] = 243;
    rejects([&] {
        qnx_portable_layout(scoped_profile, earlier_scope);
    });
    auto fractional_scoped = portable_scoped;
    fractional_scoped["mcu_projection"]["projected_fields"] =
            double(qnx_adapter("free-11-chinese-20250710-6.11.1").mcu_projected_fields);
    rejects([&] {
        qnx_portable_layout(scoped_profile, fractional_scoped);
    });
    auto wrong_scoped = portable_scoped;
    wrong_scoped["mcu_projection"] =
            qnx_mcu_projection(qnx_adapter("free-11-chinese-20260731-7.3.1").adapter);
    rejects([&] {
        qnx_portable_layout(scoped_profile, wrong_scoped);
    });
    wrong_scoped = portable_scoped;
    wrong_scoped["simulated_initial_native_state"]["hardware_adapter"] =
            "free-11-chinese-20260731-7.3.1";
    rejects([&] {
        qnx_portable_layout(scoped_profile, wrong_scoped);
    });
    wrong_scoped = portable_scoped;
    wrong_scoped["mcu_projection"]["settings_feedback_supported"] = true;
    rejects([&] {
        qnx_portable_layout(scoped_profile, wrong_scoped);
    });
    auto free = qnx_runtime_layout("free-11-chinese-20260731-7.3.1");
    qnx_runtime_metadata(metadata, free);
    const auto actual = qnx_runtime_layout(qinggan11_profile, metadata);
    auto free_network = metadata;
    free_network["interguest_network"] = qnx_interguest_contract();
    const auto connected_free = qnx_runtime_layout(qinggan11_profile, free_network);
    assert(connected_free.interguest_network == qnx_interguest_contract());
    Json free_forwarded;
    qnx_runtime_metadata(free_forwarded, connected_free);
    assert(free_forwarded.at("interguest_network") == qnx_interguest_contract());

    for (const auto &image : connected_free.images) {
        free_network["images"][image] = {
                {"file", "qnx/" + image}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
    }

    assert(qnx_portable_layout(qinggan11_profile, free_network).interguest_network ==
           qnx_interguest_contract());
    auto redirected_free = free_network;
    redirected_free["interguest_network"]["address"] = "10.0.2.2";
    rejects([&] {
        qnx_portable_layout(qinggan11_profile, redirected_free);
    });
    assert(actual.originals ==
           std::vector<std::string>({"hyp_la.img", "ifs2_la.img", "system_la.img"}));
    assert(actual.images.size() == 10 && qnx_image_roles(actual).size() == 10 &&
           actual.loaders.size() == 9);
    assert(actual.loaders.at(7) ==
           std::make_pair(std::string("gpt-primary.bin"), std::string("0xaffc0000")));
    assert(actual.loaders.at(8) ==
           std::make_pair(std::string("gpt-backup.bin"), std::string("0xbffbe000")));
    assert(actual.loaders.at(2).first == actual.loaders.at(3).first &&
           actual.loaders.at(2).second != actual.loaders.at(3).second);
    // Metadata without a hardware adapter is prepared again under any profile id.
    assert(layout_error(qinggan11_profile, old) == "MACHINE_OUTDATED");
    // The Free A11 cluster keeps the same persistent system and userdata contract as A9.
    auto persistent_free = metadata;
    persistent_free["persistence"] = persisted.at("persistence");
    const auto persistent_actual = qnx_runtime_layout(qinggan09_profile, persistent_free);
    assert(persistent_actual.persistence == persisted.at("persistence") &&
           persistent_actual.images.size() == 11 &&
           persistent_actual.images.back() == "userdata-qnx6.img");
    auto renamed_free = persistent_free;
    renamed_free["persistence"]["system_image"] = "other.img";
    rejects([&] {
        qnx_runtime_layout(qinggan11_profile, renamed_free);
    });
    Json persistent_passion = passion_metadata;
    persistent_passion["persistence"] = persisted.at("persistence");
    rejects([&] {
        qnx_runtime_layout(passion_profile, persistent_passion);
    });
    rejects([] {
        qnx_runtime_layout("unknown");
    });

    for (const auto *key :
         {"packet_bytes", "wire_fields", "projected_fields", "unsupported_fields"}) {
        auto bad = metadata;
        bad["mcu_projection"][key] = 0;
        rejects([&] {
            qnx_runtime_layout(qinggan11_profile, bad);
        });
    }

    auto fractional = metadata;
    fractional["mcu_projection"]["projected_fields"] =
            double(metadata.at("mcu_projection").at("projected_fields").get<unsigned>());
    rejects([&] {
        qnx_runtime_layout(qinggan11_profile, fractional);
    });
    const auto legacy_projection = metadata.at("mcu_projection");

    for (unsigned value = 0; value < 4; ++value) {
        auto native = metadata;
        native["simulated_initial_native_state"] = qnx_qinggan11_simulated_initial_state(
                Json{{"eps_calibrationFlag", value}}, "free-11-chinese-20260731-7.3.1");
        const auto layout = qnx_runtime_layout(qinggan11_profile, native);
        Json launch;
        qnx_runtime_metadata(launch, layout);
        assert(launch.at("simulated_initial_native_state") ==
                       native.at("simulated_initial_native_state") &&
               launch.at("mcu_projection") == legacy_projection);
        auto portable = native;

        for (const auto &image : layout.images) {
            portable["images"][image] = {
                    {"file", "qnx/" + image}, {"bytes", 1}, {"sha256", std::string(64, 'a')}};
        }

        assert(qnx_portable_layout(qinggan11_profile, portable).simulated_initial_native_state ==
               layout.simulated_initial_native_state);
        auto prior = portable;
        prior.erase("simulated_initial_native_state");
        assert(prior.size() == 4 && qnx_portable_layout(qinggan11_profile, prior)
                                            .simulated_initial_native_state.is_null());
        auto extra = portable;
        extra["unknown"] = 1;
        rejects([&] {
            qnx_portable_layout(qinggan11_profile, extra);
        });
        auto wrong = native;
        wrong["simulated_initial_native_state"]["fields"]["eps_calibrationFlag"]["width"] = 1;
        rejects([&] {
            qnx_runtime_layout(qinggan11_profile, wrong);
        });
        wrong = native;
        wrong["simulated_initial_native_state"]["fields"]["eps_calibrationFlag"]["value"] = 4;
        rejects([&] {
            qnx_runtime_layout(qinggan11_profile, wrong);
        });
        wrong = old;
        wrong["simulated_initial_native_state"] = native.at("simulated_initial_native_state");
        rejects([&] {
            qnx_runtime_layout("legacy-fixture", wrong);
        });
    }

    assert(qnx_runtime_layout(qinggan11_profile, metadata)
                   .simulated_initial_native_state.is_null());
    std::cout << "qinggan09, qinggan11 and Passion adapter layouts passed; no VM\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

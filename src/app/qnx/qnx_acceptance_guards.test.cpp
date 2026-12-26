#include "error.hpp"
#include "os/socket.hpp"
#include "process.hpp"
#include "qnx_acceptance.hpp"
#include "qnx_run_budget.hpp"
#include "quickboot.hpp"
#include "scratch_directory.hpp"
#include <cassert>
#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
using namespace voyemu;

static void acceptance_qmp_port_selection() {
    constexpr unsigned preferred = 5678;
    const os::SocketLibrary sockets;

    assert(sockets.error() == 0);
    const os::SocketCloser listener{os::open_private_tcp_socket()};
    assert(listener.socket != os::no_socket);
    assert(os::exclusive_address(listener.socket));

    if (tcp_port_free(preferred)) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(preferred);

        if (os::bind_socket(listener.socket, reinterpret_cast<const sockaddr *>(&address),
                            sizeof address)) {
            assert(os::listen_socket(listener.socket, 1));
        }
    }

    assert(!tcp_port_free(preferred));
    const auto alternative = qnx_acceptance_qmp_port(Json::object());
    assert(alternative != preferred && tcp_port_free(alternative));
    assert(qnx_acceptance_qmp_port(Json{{"qmp_port", alternative}}) == alternative);

    for (const auto &denied : {Json(preferred), Json(-1), Json(1023), Json(65536),
                               Json(alternative + 0.5), Json((1ULL << 32) + alternative)}) {
        bool rejected = false;
        try {
            (void)qnx_acceptance_qmp_port(Json{{"qmp_port", denied}});
        } catch (const VoyemuError &error) {
            rejected = error.code() == "QNX_PACKAGE_ACCEPTANCE";
        }

        assert(rejected);
    }

    assert(!tcp_port_free(preferred));
    std::cout
            << "QNX cold acceptance selects a free loopback QMP port and honours explicit ports\n";
}

static void probe_reset_case(const std::filesystem::path &root, bool changed) {
    Json evidence = Json::object();
    QnxAcceptanceProbe probe{7};
    Json qnx{{"generation", 7},
             {"status", "running"},
             {"vehicle", {{"source_sequence", 2}, {"status", "guest_acknowledged"}}},
             {"presentation", {{"generation", 7}, {"after_timestamp_ns", 100}}}};
    const auto png = [](std::uint8_t color) {
        return output::png_frame(std::vector<std::uint8_t>(16, color), 2, 2, true);
    };
    const Json owner{{"source", "original-OEM-Screen-BMP"},
                     {"screen_stream", true},
                     {"producer_address", 0x50010000}};
    const auto projection =
            qnx_mcu_projection(qnx_adapter("free-11-chinese-20260731-7.3.1").adapter);

    qnx["vehicle"].update({{"fields", projection.at("projected_fields")},
                           {"full_wire_verified", false},
                           {"mcu_projection", projection}});
    const auto typed = [&](std::uint64_t timestamp) {
        return qnx_qinggan11_post_ack_frame(qnx, owner, owner, timestamp, probe.revision,
                                            projection);
    };
    assert(typed(101));
    probe.begin(root, png(10), evidence);
    const auto first = evidence.at("input_probe").at("initial_frame");
    const Json values{{"speed", 42}};
    probe.patched(values, 2, evidence);
    probe.sent -= std::chrono::seconds(5);
    assert(probe.ready(qnx, 101));
    // Reset during encoding: no final artifact or ACK may escape.
    assert(!probe.publish(root, png(20), evidence, false, projection, 101));
    assert(!std::filesystem::exists(root / "cluster.png"));
    assert(!evidence.at("input_probe").contains("guest_acknowledged"));
    qnx["generation"] = 8;
    assert(qnx_startup_outcome(qnx, probe.generation, false) == QnxStartup::generation_changed);
    probe.restart(qnx, evidence);
    assert(!probe.revision && !evidence.contains("input_probe"));
    assert(evidence.at("restart").at("from_generation") == 7);
    assert(!qnx_probe_frame(qnx, 0, 101));
    qnx["presentation"] = {{"generation", 8}, {"after_timestamp_ns", 150}};
    assert(typed(151) && qnx_probe_frame(qnx, 0, 151));
    probe.begin(root, png(30), evidence);
    // Replaying the same values can advance both sequences without changing the
    // display.
    probe.patched(values, 3, evidence);
    qnx["vehicle"]["sequence"] = 80;
    assert(!typed(151) && !probe.ready(qnx, 151));
    qnx["vehicle"]["sequence"] = 81;
    qnx["vehicle"]["source_sequence"] = 3;
    qnx["presentation"]["after_timestamp_ns"] = 200;
    assert(!typed(200) && !probe.ready(qnx, 200));
    assert(typed(201));
    assert(!probe.ready(qnx, 201));
    probe.sent -= std::chrono::seconds(5);
    assert(probe.ready(qnx, 201));
    assert(probe.publish(root, png(changed ? 40 : 30), evidence, true, projection, 201));
    const auto &current = evidence.at("input_probe");
    assert(current.at("frame_timestamp_ns") == 201);
    assert(current.at("pixels_changed") == changed);
    assert(current.at("visible_effect_verified") == false);
    const auto &second = current.at("initial_frame");
    const auto &frame = evidence.at("frame");
    assert(current.at("revision") == 3 && current.at("values") == values);
    assert(current.at("generation") == 8 && current.at("guest_acknowledged") == true);
    assert(first.at("file") != second.at("file") && first.at("sha256") != second.at("sha256"));
    assert(frame.at("generation") == 8 && frame.at("file") == (root / "cluster.png").string());

    for (const auto &item : {first, second, frame}) {
        assert(item.at("sha256") == sha256_file(item.at("file").get<std::string>()));
    }
}

static void probe_reset(const std::filesystem::path &root) {
    probe_reset_case(root / "same", false);
    probe_reset_case(root / "different", true);
}

int main() try {
    acceptance_qmp_port_selection();
    assert(qnx_source_acceptance_seconds(QnxEngine::hvf) == 90);
    assert(qnx_source_acceptance_seconds(QnxEngine::tcg_file) == 10800);
    // HVF keeps its host deadlines; TCG stretches them by the ratio of the acceptance budgets.
    assert(qnx_guest_deadline(QnxEngine::hvf, std::chrono::seconds(300)) ==
           std::chrono::seconds(300));
    assert(qnx_guest_deadline(QnxEngine::tcg_file, std::chrono::seconds(300)) ==
           std::chrono::seconds(300 * qnx_source_acceptance_seconds(QnxEngine::tcg_file) / 90));
    assert(qnx_guest_sync(QnxEngine::hvf) == std::chrono::milliseconds(5000) &&
           qnx_cluster_close_extra(QnxEngine::hvf) == std::chrono::milliseconds(0));
    assert(qnx_guest_sync(QnxEngine::tcg_file) ==
                   std::chrono::milliseconds(
                           5000 * qnx_source_acceptance_seconds(QnxEngine::tcg_file) / 90) &&
           qnx_cluster_close_extra(QnxEngine::tcg_file) ==
                   qnx_guest_sync(QnxEngine::tcg_file) - std::chrono::milliseconds(5000));
    assert(qnx_cluster_seconds_valid(QnxEngine::hvf, 3600, Json::object()));
    assert(!qnx_cluster_seconds_valid(QnxEngine::hvf, 3601, Json::object()));
    assert(qnx_cluster_seconds_valid(QnxEngine::tcg_file, 3600, Json::object()));
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 0, Json::object()));
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10801, Json::object()));
    auto rejects = [](auto call) {
        bool rejected = false;
        try {
            call();
        } catch (const std::exception &) {
            rejected = true;
        }

        assert(rejected);
    };
    const std::vector<std::uint64_t> copies{1388636631, 15956};
    const auto required = qnx_acceptance_disk_required(copies);
    assert(required == 19642263595ULL);
    rejects([&] {
        qnx_acceptance_require_disk(required - 1, copies);
    });
    qnx_acceptance_require_disk(required, copies);
    qnx_acceptance_require_disk(required + 1, copies);
    const auto passion_required = qnx_acceptance_disk_required(copies, 11713);
    assert(passion_required - required == (std::uint64_t(11713 - 8192) << 20));
    rejects([&] {
        qnx_acceptance_require_disk(passion_required - 1, copies, 11713);
    });
    qnx_acceptance_require_disk(passion_required, copies, 11713);
    rejects([] {
        qnx_acceptance_disk_required({}, 8193);
    });
    assert(qnx_acceptance_disk_required({}) == (17ULL << 30));
    assert(qnx_acceptance_disk_reserve == (8ULL << 30));
    assert(!qnx_acceptance_disk_reserve_available(qnx_acceptance_disk_reserve - 1));
    assert(qnx_acceptance_disk_reserve_available(qnx_acceptance_disk_reserve));
    assert(qnx_acceptance_disk_reserve_available(qnx_acceptance_disk_reserve + 1));
    assert(qnx_acceptance_disk_required(
                   {std::numeric_limits<std::uint64_t>::max() - (17ULL << 30)}) ==
           std::numeric_limits<std::uint64_t>::max());
    rejects([] {
        qnx_acceptance_disk_required(
                {std::numeric_limits<std::uint64_t>::max() - (17ULL << 30), 1});
    });
    rejects([] {
        qnx_acceptance_disk_required({std::numeric_limits<std::uint64_t>::max()});
    });
    rejects([] {
        accept_qnx_images("relative", "qinggan09", "request.json", "output");
    });
    const ScratchDirectory scratch("qnx-acceptance-guards");
    const auto &root = scratch.path();
    ensure_private_directory(root / "profiles");
    ensure_private_directory(root / "src/app/qnx");
    std::ofstream(root / "src/app/qnx/qnx_prepare.cpp") << "source fixture";
    const auto engine = root / "qemu-system-aarch64.exe";
    {
        std::ofstream file(engine, std::ios::binary);
        file << "owned Windows engine fixture";
    }
    const auto engine_pin = sha256_file(engine);
    Json launch = {{"qemu", {{"executable", engine.string()}}},
                   {"pins", Json::array({{{"path", engine.string()}, {"sha256", engine_pin}}})},
                   {"qnx_file_backend",
                    {{"schema", 1}, {"version", "11.1.2"}, {"engine_sha256", engine_pin}}},
                   {"persistent_storage",
                    {{"schema", 1}, {"system", "system.img"}, {"userdata", "userdata.img"}}}};
    launch["source_acceptance"] = true;
    assert(qnx_cluster_seconds_valid(QnxEngine::tcg_file, 3601, launch, true));
    assert(qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, launch, true));
    assert(!qnx_cluster_seconds_valid(QnxEngine::hvf, 10800, launch));
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10801, launch, true));
    auto bad = launch;
    bad.erase("qnx_file_backend");
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    // QEMU outside Windows maps the RAM file natively and carries no file backend capability.
    assert(qnx_source_acceptance_seconds(QnxEngine::tcg_file) == 10800);
    assert(qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, false));
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10801, bad, false));
    bad = launch;
    bad["qnx_file_backend"]["engine_sha256"] = std::string(64, '0');
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["qnx_file_backend"]["version"] = "11.1.0";
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["qnx_file_backend"]["schema"] = true;
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["pins"][0]["sha256"] = std::string(64, '0');
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["pins"].push_back(bad["pins"][0]);
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad.erase("persistent_storage");
    assert(qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad.erase("source_acceptance");
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["source_acceptance"] = 1;
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    bad = launch;
    bad["qemu"]["executable"] = (root / "missing.exe").string();
    assert(!qnx_cluster_seconds_valid(QnxEngine::tcg_file, 10800, bad, true));
    rejects([&] {
        accept_qnx_images(root, "../foreign", root / "missing.json", root / ".local/build/output");
    });
    const auto local = root / ".local";
    const auto build = local / "build";
    const auto request = build / "tmp/request.json";
    write_private_json(request, {{"schema", 2}, {"profile", "qinggan09"}});
    const auto request_pin = sha256_file(request);
    const auto request_identity = cache_file_identity(request);

    try {
        accept_qnx_images(root, "qinggan09", request, build / "output");
        throw std::runtime_error("QNX acceptance accepted an invalid request schema");
    } catch (const VoyemuError &error) {
        if (std::string_view(error.what()) != "QNX_PACKAGE_ACCEPTANCE: request identity") {
            throw;
        }
    }

    assert(sha256_file(request) == request_pin && cache_file_identity(request) == request_identity);
    unsigned local_entries = 0;

    for (const auto &entry : std::filesystem::recursive_directory_iterator(local)) {
        ++local_entries;
        assert(entry.path() == build || entry.path() == request.parent_path() ||
               entry.path() == request);
    }

    assert(local_entries == 3);
    const auto installed = root / "installed-project", installed_build = installed / ".local/build",
               installed_request = installed_build / "tmp/request.json";
    ensure_private_directory(installed / "profiles");
    ensure_private_directory(installed / "src");
    write_private_json(installed_request, {{"schema", 2}, {"profile", "qinggan09"}});

    try {
        accept_qnx_images(installed, "qinggan09", installed_request, installed_build / "output");
        throw std::runtime_error("QNX acceptance accepted an invalid request schema");
    } catch (const VoyemuError &error) {
        if (std::string_view(error.what()) != "QNX_PACKAGE_ACCEPTANCE: request identity") {
            throw;
        }
    }

    probe_reset(root / "probe");
    const Json owner = {{"schema", 1},
                        {"source", "original-OEM-Screen-BMP"},
                        {"producer_address", 0x50010000},
                        {"screen_stream", true}};
    const auto projection =
            qnx_mcu_projection(qnx_adapter("free-11-chinese-20260731-7.3.1").adapter);
    Json delivery = {{"vehicle",
                      {{"status", "guest_acknowledged"},
                       {"fields", projection.at("projected_fields")},
                       {"source_sequence", 2},
                       {"full_wire_verified", false},
                       {"mcu_projection", projection}}},
                     {"presentation", {{"after_timestamp_ns", 100}}}};
    assert(qnx_qinggan11_post_ack_frame(delivery, owner, owner, 101, 2, projection));
    const auto projection_611 =
            qnx_mcu_projection(qnx_adapter("free-11-chinese-20250710-6.11.1").adapter);
    auto delivery_611 = delivery;
    delivery_611["vehicle"]["fields"] =
            qnx_adapter("free-11-chinese-20250710-6.11.1").mcu_projected_fields;
    delivery_611["vehicle"]["mcu_projection"] = projection_611;
    assert(qnx_qinggan11_post_ack_frame(delivery_611, owner, owner, 101, 2, projection_611));
    // Each adapter names itself, so the equal scopes of the two firmwares stay distinct.
    assert(!qnx_qinggan11_post_ack_frame(delivery_611, owner, owner, 101, 2, projection));
    assert(!qnx_qinggan11_post_ack_frame(delivery, owner, owner, 101, 2, projection_611));

    auto provisional = owner;
    provisional.erase("screen_stream");
    provisional["producer_address"] = 0x50001000;
    assert(!qnx_qinggan11_post_ack_frame(delivery, provisional, provisional, 101, 2, projection));
    assert(!qnx_qinggan11_post_ack_frame(delivery_611, provisional, provisional, 101, 2,
                                         projection_611));

    for (const auto adapter : {qnx_adapter("free-11-chinese-20250710-6.11.1").adapter,
                               qnx_adapter("free-11-chinese-20260731-7.3.1").adapter,
                               qnx_adapter("passion-11-russian-20260403-2.1.4.80").adapter}) {
        const auto platform = qnx_adapter(adapter).platform;
        Json stable;
        assert(!qnx_acceptance_frame_owner(platform, provisional, stable) && stable.is_null());
        auto unverified = owner;
        unverified["screen_stream"] = false;
        assert(!qnx_acceptance_frame_owner(platform, unverified, stable) && stable.is_null());
        unverified["screen_stream"] = 1;
        assert(!qnx_acceptance_frame_owner(platform, unverified, stable) && stable.is_null());
        assert(qnx_acceptance_frame_owner(platform, owner, stable) && stable == owner);
        assert(qnx_acceptance_frame_owner(platform, owner, stable));

        auto other = owner;
        other["producer_address"] = 0x50002000;
        bool producer_rejected = false;
        try {
            (void)qnx_acceptance_frame_owner(platform, other, stable);
        } catch (const VoyemuError &error) {
            producer_rejected = error.code() == "QNX_PACKAGE_ACCEPTANCE";
        }

        assert(producer_rejected && stable == owner);
    }

    Json legacy;
    assert(qnx_acceptance_frame_owner(QnxGuestPlatform::qinggan09, provisional, legacy));

    std::vector<std::byte> sparse(1920 * 720 * 4);
    assert(!qnx_native_frame_nonblank(sparse, 1920, 720));
    std::fill(sparse.begin(), sparse.end(), std::byte{255});
    assert(!qnx_native_frame_nonblank(sparse, 1920, 720));
    std::fill(sparse.begin(), sparse.end(), std::byte{});
    sparse[100] = std::byte{255};
    assert(!qnx_native_frame_nonblank(sparse, 1920, 720));

    for (unsigned y = 20; y < 40; ++y) {
        for (unsigned x = 50; x < 200; ++x) {
            sparse[static_cast<std::size_t>(y * 1920 + x) * 4] =
                    std::byte{static_cast<unsigned char>(65 + x % 190)};
        }
    }

    assert(!qnx_native_frame_nonblank(sparse, 1920, 720));

    for (unsigned y = 490; y < 510; ++y) {
        for (unsigned x = 1400; x < 1500; ++x) {
            sparse[(y * 1920 + x) * 4 + 1] = std::byte{static_cast<unsigned char>(65 + x % 190)};
        }
    }

    assert(qnx_native_frame_nonblank(sparse, 1920, 720));
    assert(!qnx_native_frame_nonblank(sparse, 1919, 720));

    assert(!qnx_qinggan11_post_ack_frame(delivery, owner, owner, 100, 2, projection));
    assert(!qnx_qinggan11_post_ack_frame(delivery, owner, owner, 101, 3, projection));
    auto foreign = owner;
    foreign["producer_address"] = 0x50011000;
    assert(!qnx_qinggan11_post_ack_frame(delivery, foreign, owner, 101, 2, projection));
    auto missing = delivery;
    missing["vehicle"].erase("mcu_projection");
    assert(!qnx_qinggan11_post_ack_frame(missing, owner, owner, 101, 2, projection));
    auto wrong = delivery;
    wrong["vehicle"]["mcu_projection"]["projected_fields"] =
            double(projection.at("projected_fields").get<unsigned>());
    assert(!qnx_qinggan11_post_ack_frame(wrong, owner, owner, 101, 2, projection));
    wrong = delivery;
    wrong["vehicle"]["fields"] = 579;
    assert(!qnx_qinggan11_post_ack_frame(wrong, owner, owner, 101, 2, projection));
    wrong = delivery;
    wrong["vehicle"]["full_wire_verified"] = true;
    assert(!qnx_qinggan11_post_ack_frame(wrong, owner, owner, 101, 2, projection));
    wrong = delivery;
    wrong["vehicle"]["source_sequence"] = -1;
    assert(!qnx_qinggan11_post_ack_frame(wrong, owner, owner, 101, 2, projection));
    std::cout
            << "QNX cold acceptance rejects invalid root/profile/request before VM or output publication\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

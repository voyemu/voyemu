#include "navigation_admission.hpp"
#include "graphics/screen_navigation_feed.hpp"
#include "ivicast_fixture.hpp"
#include "navigation_live.hpp"
#include "navigation_test_fixture.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

using namespace voyemu;
using media::NavigationBinding;
using media::NavigationKey;
using media::NavigationView;
using media::ReadClock;

namespace {
const std::string &activity() {
    static const std::string value =
            "com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity";

    return value;
}

// The stock projection of one show, reduced from the navigation_ipc fixtures.
struct StorageFixture {
    Json projection;

    static StorageFixture make(NavigationView view, std::string size = "2 x 2") {
        StorageFixture f;
        f.projection = {{"source_instance", "service"},
                        {"session_id", "session"},
                        {"guest_boot_id", "boot"},
                        {"android_generation", 1},
                        {"cluster_generation", 2},
                        {"cluster_alive", true},
                        {"cluster_incarnation", "qnxboot"},
                        {"android_pid", 50},
                        {"cluster_pid", 60},
                        {"serial_port", 7000},
                        {"grpc_port", 7100},
                        {"vm_pid", 50}};
        const std::string sender = " sub=4 pid=44 uid=10001";
        const auto category = view == NavigationView::small ? "qg.car.cluster.NAVI_SMALL"
                                                            : "qg.car.cluster.NAVI_FULL";
        const auto identity = std::string(" ivc=1 show=3 seq8=43 category=") + category + sender;
        f.projection["presentation"] = navigation_test::journal(
                identity, std::string(" ivc=1 seq8=43 category=") + category, category);
        f.projection["link"] = {{"generation", 1}, {"state", "connected"}};
        navigation_test::evidence(f.projection, identity, false, size);

        return f;
    }
};

// One private-channel reply: the 17-field ASCII header, then 2x2 packed rows.
std::string frame_bytes(std::uint64_t ivc, std::uint64_t show, std::uint64_t number,
                        std::uint64_t producer_ns, std::uint64_t now, unsigned char alpha = 255,
                        std::uint64_t display = 9,
                        std::string rows = "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff"
                                           "\xff\xff\xff\xff") {
    const std::string fields = std::to_string(ivc) + " " + std::to_string(show) +
                               " 43 4 44 10001 4 7 2 11 " + std::to_string(display) + " 2 2 101 " +
                               std::to_string(number) + " " + std::to_string(producer_ns) + " " +
                               std::to_string(now) + "\n";

    for (std::size_t at = 3; at < rows.size(); at += 4) {
        rows[at] = static_cast<char>(alpha);
    }

    return fields + rows;
}

AdmissionFrame frame(std::string bytes) {
    return {std::move(bytes), ReadClock::now() - std::chrono::milliseconds(50), ReadClock::now()};
}

struct Measured {
    AdmissionMeasurements all;

    static Measured make() {
        Measured out;
        const StorageFixture stock = StorageFixture::make(NavigationView::full);
        Json history = stock.projection;
        // The session identity the header carries; the Frame owner claim fields
        // of the Session enter through AdmissionScreen below.
        history["session_id"] = "session";
        out.all.history = history;
        out.all.instance = "service";
        out.all.screen = {"session", "qnxboot", "99", 2, 60, 5};
        out.all.ivicast = NavigationKey{"session",
                                        "boot",
                                        "qnxboot",
                                        1,
                                        2,
                                        1,
                                        3,
                                        43,
                                        NavigationView::full,
                                        44,
                                        10001,
                                        12,
                                        4,
                                        {activity(), navigation_test::window(), activity() + "#0",
                                         "Cluster-Navi-Display/ImageReader", 77, 10004, 9, 123},
                                        60,
                                        5,
                                        "99"};
        out.all.first = frame(frame_bytes(1, 3, 1, 200, 260));
        out.all.next = {};

        return out;
    }
};

bool admits(const AdmissionMeasurements &measure, NavigationBinding &out) {
    if (auto binding = admission_from_measurement(measure)) {
        out = *binding;

        return true;
    }

    return false;
}
} // namespace

// Reduced Android 11 sequences. Event order, monotonic times, subscriptions,
// displays, shows and publications are original; process identities are synthetic.
static void replay_navigation() {
    const std::vector<std::vector<std::string>> batches{
            {"event=25 mono_ns=387597473851 0x80 ivc=1 seq8=3 category=qg.car.cluster.NAVI_FULL switch=1 subscribers=4",
             "event=26 mono_ns=387597479059 open ivc=1 show=3 seq8=3 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=27 mono_ns=387597533476 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=3 pid=77 uid=10004",
             "event=28 mono_ns=387597547434 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=1 pid=31 uid=10001",
             "event=29 mono_ns=387597556976 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=2 pid=32 uid=10001",
             "event=30 mono_ns=387597567601 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=4 pid=44 uid=10001",
             "event=31 mono_ns=388026223184 txn5 observation=2 ambiguous=true ivc=1 show=3 seq8=3 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=32 mono_ns=388026230393 attachment observation=2 display=6 surfaceEvent=2 floor_ns=387847844976 ivc=1 show=3 seq8=3 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=33 mono_ns=388028074018 0x60 submitted=true publication=7 observation=2 surfaceEvent=2 ivc=1 show=3 seq8=3 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=34 mono_ns=388047349268 txn3 pid=77 state=1",
             "event=35 mono_ns=448047779046 cancel ivc=1 show=3 seq8=3 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001"},
            {"event=55 mono_ns=1067870269675 0x80 ivc=1 seq8=5 category=qg.car.cluster.NAVI_FULL switch=1 subscribers=4",
             "event=56 mono_ns=1067870274717 open ivc=1 show=5 seq8=5 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=57 mono_ns=1067870327717 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=5 pid=77 uid=10004",
             "event=58 mono_ns=1067870433009 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=1 pid=31 uid=10001",
             "event=59 mono_ns=1067870455342 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=2 pid=32 uid=10001",
             "event=60 mono_ns=1067870467259 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=4 pid=44 uid=10001",
             "event=61 mono_ns=1068032720092 txn3 pid=77 state=1",
             "event=62 mono_ns=1068124437300 txn5 observation=4 ambiguous=true ivc=1 show=5 seq8=5 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=63 mono_ns=1068124454300 attachment observation=4 display=9 surfaceEvent=4 floor_ns=1067970525634 ivc=1 show=5 seq8=5 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=64 mono_ns=1068128770634 0x60 submitted=true publication=14 observation=4 surfaceEvent=4 ivc=1 show=5 seq8=5 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=65 mono_ns=1212257054452 txn4 pid=77 category=qg.car.cluster.NAVI_FULL switch=2",
             "event=66 mono_ns=1212257067619 cancel ivc=1 show=5 seq8=5 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001"},
            {"event=88 mono_ns=1254681288848 0x80 ivc=1 seq8=8 category=qg.car.cluster.NAVI_FULL switch=1 subscribers=4",
             "event=89 mono_ns=1254681294639 open ivc=1 show=8 seq8=8 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=90 mono_ns=1254681333556 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=5 pid=77 uid=10004",
             "event=91 mono_ns=1254681345723 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=1 pid=31 uid=10001",
             "event=92 mono_ns=1254681355098 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=2 pid=32 uid=10001",
             "event=93 mono_ns=1254681364723 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=4 pid=44 uid=10001",
             "event=94 mono_ns=1254895551181 txn5 observation=5 ambiguous=true ivc=1 show=8 seq8=8 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=95 mono_ns=1254895565389 attachment observation=5 display=12 surfaceEvent=5 floor_ns=1254756772514 ivc=1 show=8 seq8=8 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=96 mono_ns=1254895805014 0x60 submitted=true publication=19 observation=5 surfaceEvent=5 ivc=1 show=8 seq8=8 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=97 mono_ns=1255103805640 txn3 pid=77 state=1",
             "event=98 mono_ns=1332380637885 txn4 pid=77 category=qg.car.cluster.NAVI_FULL switch=2",
             "event=99 mono_ns=1332380646885 cancel ivc=1 show=8 seq8=8 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001"},
            {"event=120 mono_ns=1497223674880 0x80 ivc=1 seq8=11 category=qg.car.cluster.NAVI_FULL switch=1 subscribers=4",
             "event=121 mono_ns=1497223680505 open ivc=1 show=11 seq8=11 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=122 mono_ns=1497223724838 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=5 pid=77 uid=10004",
             "event=123 mono_ns=1497223738713 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=1 pid=31 uid=10001",
             "event=124 mono_ns=1497223748088 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=2 pid=32 uid=10001",
             "event=125 mono_ns=1497223760088 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 sub=4 pid=44 uid=10001",
             "event=126 mono_ns=1497580900213 txn5 observation=6 ambiguous=true ivc=1 show=11 seq8=11 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=127 mono_ns=1497581806797 attachment observation=6 display=15 surfaceEvent=6 floor_ns=1497440991047 ivc=1 show=11 seq8=11 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=128 mono_ns=1497581974963 0x60 submitted=true publication=24 observation=6 surfaceEvent=6 ivc=1 show=11 seq8=11 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001",
             "event=129 mono_ns=1497667514047 txn3 pid=77 state=1",
             "event=130 mono_ns=1665779194877 cancel ivc=1 show=11 seq8=11 category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001"},
    };

    for (const auto &batch : batches) {
        const auto identity = batch.at(1).substr(batch.at(1).find(" ivc="));
        auto history = Json{{"link", {{"state", "connected"}, {"generation", 1}}},
                            {"presentation", Json::array()}};
        unsigned display{};

        for (const auto &entry : batch) {
            if (entry.find(" cancel ") != entry.npos || entry.find(" txn4 ") != entry.npos) {
                break;
            }

            if (entry.find(" attachment ") != entry.npos) {
                assert(navigation_number(entry, " display=", display));
            }

            history["presentation"].push_back(entry);
        }

        navigation_test::evidence(history, identity, false);
        auto &e = history["navigation"];
        e["candidate"]["logical_display"] = display;

        for (auto &probe : e["samples"]) {
            auto &text = probe["value"].get_ref<std::string &>();

            for (std::string marker : {"mDisplayId=", "displayId "}) {
                for (auto pos = text.find(marker); pos != text.npos;
                     pos = text.find(marker, pos + 1)) {
                    text.replace(pos + marker.size(), 1, std::to_string(display));
                }
            }
        }

        const auto output = navigation_pair(history);
        assert(output && output->surface.logical_display == display);
        auto &events = history["presentation"];

        for (std::size_t i = events.size(); i < batch.size(); ++i) {
            e["presentation_after"].push_back(batch[i]);
            assert(!navigation_pair(history));
        }

        e["presentation_after"] = events;

        for (auto &entry : events) {
            auto &line = entry.get_ref<std::string &>();
            auto at = line.find("txn3 ");

            if (at == line.npos) {
                continue;
            }

            const auto original = line;

            for (auto invalid :
                 {"txn3 pid=31 state=1", "txn3 pid=77 state=2", "txn3 pid=77 state=10",
                  "txn3 pid=77 state=1 extra", "cancel", "death", "txn4 switch=2"}) {
                line = original.substr(0, at) + invalid;
                assert(!navigation_pair(history));
            }

            line = original;
        }

        assert(navigation_pair(history));
        auto rewrite = history;
        auto &first = rewrite["navigation"]["presentation_after"][0].get_ref<std::string &>();
        const auto at = first.find("mono_ns=") + 8;
        first.replace(at, first.find(' ', at) - at, "1");
        assert(!navigation_pair(rewrite));
        auto disconnected = history;
        disconnected["navigation"]["link_after"]["state"] = "disconnected";
        assert(!navigation_pair(disconnected));
        disconnected["navigation"]["link_after"] = {{"state", "connected"}, {"generation", 2}};
        assert(!navigation_pair(disconnected));
        auto stale = history;
        stale["navigation"]["local_after"] = "";
        assert(!navigation_pair(stale));
        std::cout << "exchange " << batch.front().substr(0, batch.front().find(' '))
                  << " show=" << output->exchange.show << " revoke=ok\n";
    }
}

static void replay_surface_pair() {
    // Android 11 SF output. Keep display 9 distinct from stack 5 in the fixture.
    const auto layer = [](const std::string &name) {
        return "+ BufferQueueLayer (" + name + ")\nlayerStack=   5\n";
    };
    const auto name = activity() + "#0";
    const auto child = layer("SurfaceView - " + name), parent = layer(name);
    const auto pair = child + parent;
    auto m = Measured::make().all;
    auto &history = m.history;
    auto &e = history["navigation"];
    auto &surface = m.ivicast.value().surface;

    surface.window.replace(surface.window.find("stack=23"), 8, "stack=5");
    surface.layer = "SurfaceView - " + name + " | " + name;
    e["candidate"]["window"] = surface.window;
    e["candidate"]["layer"] = surface.layer;
    history["navigation_layers"] = pair;
    e["layers_after"] = pair;

    for (auto index : {1, 4}) {
        auto &text = e["samples"][index]["value"].get_ref<std::string &>();

        for (auto at = text.find("layerStack 23"); at != text.npos;
             at = text.find("layerStack 23")) {
            text.replace(at, 13, "layerStack 5");
        }
    }

    assert(admission_from_measurement(m));
    const auto &samples = e.at("samples");
    auto output = [&](const std::string &layers) {
        std::string reason;

        return navigation_output(history.at("presentation"), history.at("link"),
                                 history.at("navigation_local").get<std::string>(), layers,
                                 navigation_test::windows(),
                                 samples[1].at("value").get<std::string>(),
                                 navigation_test::processes(), reason);
    };
    assert(output(pair) && output(parent));
    auto other = child;
    other.replace(other.find("#0"), 2, "#1");
    auto wrong_stack = child;
    wrong_stack[wrong_stack.size() - 2] = '6';

    for (const auto &invalid :
         {child, parent + child, child + child, parent + parent, child + layer("foreign#0"),
          layer("SurfaceView - foreign#0") + parent, other + parent, wrong_stack + parent,
          pair + parent, pair + "tail", pair + "\n", pair.substr(0, pair.size() - 1)}) {
        assert(!output(invalid));
    }

    e["layers_after"] = parent;
    assert(!navigation_pair(history));
    e["layers_after"] = layer("SurfaceView - " + activity() + "#1") + layer(activity() + "#1");
    assert(!navigation_pair(history));
    e["layers_after"] = pair;

    auto reject = [&](int index, std::string_view from, std::string_view to) {
        auto changed = history;
        auto &text = changed["navigation"]["samples"][index]["value"].get_ref<std::string &>();
        text.replace(text.find(from), from.size(), to);
        assert(!navigation_pair(changed));
    };
    reject(3, "rootTaskId=41", "rootTaskId=42");
    reject(3, "mDisplayId=9", "mDisplayId=0");
    reject(3, "0xabc", "0xdef");
    reject(3, "", navigation_test::windows());
    reject(4, "displayId 9", "displayId 8");
    reject(4, "layerStack 5", "layerStack 6");
    reject(5, "start_ticks 123", "start_ticks 124");
}

// Reuse seq8 and view on purpose. Neither identifies the service or the TCP stream.
static AdmissionMeasurements cast_measurement(std::string instance, unsigned ivc, bool later) {
    auto m = Measured::make().all;
    auto &h = m.history;

    h["source_instance"] = m.instance = std::move(instance);
    h["graphics_incarnations_sha256"] = "workers";
    h["link"] = {{"state", "connected"}, {"generation", ivc},        {"reconnects", ivc - 1},
                 {"malformed", 0},       {"heartbeat_replies", ivc}, {"last_reply_age_ms", 0u}};
    const auto generation = std::to_string(ivc);
    const std::string category = "qg.car.cluster.NAVI_FULL";
    const auto request = " seq8=43 category=" + category;
    const auto show = std::to_string(3 + later);
    const auto identity = " ivc=" + generation + " show=" + show + request +
                          " sub=4 pid=44 uid=10001";
    h["presentation"] = navigation_test::journal(identity, " ivc=" + generation + request, category,
                                                 101, 7 + later, 2 + later, 11 + later);
    navigation_test::evidence(h, identity, false);
    auto &k = m.ivicast.value();
    k.ivc = ivc;
    k.show = 3 + later;
    m.first = frame(generation + " " + show + " 43 4 44 10001 4 " + (later ? "8 3 12" : "7 2 11") +
                    " 9 2 2 101 1 200 260\n" + std::string(16, '\xff'));
    assert(admission_from_measurement(m)); // The Android and frame fences agree independently.

    return m;
}

static void cast_sessions() {
    const std::string a = "11111111-1111-4111-8111-111111111111";
    const std::string b = "22222222-2222-4222-8222-222222222222";
    const auto path =
            std::filesystem::current_path() /
            ("cast-" + std::to_string(ReadClock::now().time_since_epoch().count()) + ".bin");
    enum Stream {
        same,
        reconnect,
        fresh_monitor
    };
    struct Case {
        const char *name;
        Stream stream;
        const std::string &instance;
        unsigned ivc;
        bool later, allowed;
    };
    // Without independent evidence even fresh observations cannot rebase the stream.
    const Case cases[] = {
            {"reconnect", reconnect, a, 2, true, true},
            {"java", reconnect, b, 1, false, false},
            {"qnx", fresh_monitor, a, 2, true, false},
            {"old-source", reconnect, a, 1, false, false},
            {"replay", same, a, 1, false, false},
            {"new-show", same, a, 1, true, true},
            {"uuid-new-show", same, b, 1, true, false},
            {"uuid-replay", same, b, 1, false, false},
    };

    for (const auto &[name, stream, instance, ivc, later, allowed] : cases) {
        {
            LiveNavigation live(path, "session", 2);
            graphics::ScreenNavigationFeed receiver(path);
            CastFixture relay;
            auto exchange = [&](unsigned start) {
                relay.open();
                relay.sync();
                relay.ready();
                const auto cast = relay.event(start);
                assert(cast.request && cast.sequence == 43 && cast.view == 4);
                live.observe(cast);

                return cast;
            };

            if (stream != fresh_monitor) {
                std::vector<std::uint8_t> receipt;
                relay.wire = [&](bool qnx, const auto &packet) {
                    if (!qnx) {
                        receipt = packet;
                    }

                    relay.monitor.ethernet(packet, qnx, relay.now);
                };
                const auto old = exchange(9);
                relay.wire = {};
                auto first = cast_measurement(a, 1, false);
                assert(live.publish(first, old) && receiver.poll().frame);

                if (stream == reconnect) {
                    relay.packet(false, 17, {});
                    live.observe(relay.event(9));
                    relay.connect();
                    auto replay = relay;
                    replay.open();
                    replay.sync();
                    // Replay the exact old segment, then cover even its payload length.
                    assert(receipt.size() == 54 + CastFixture::receipt().size());
                    replay.monitor.ethernet(receipt, false, replay.now);
                    replay.sequence[0] += 20;
                    replay.packet(true, 16, {});
                    assert(!replay.event(17).request);
                } else {
                    live.observe(relay.event(19)); // STOP, no TCP disconnect
                }

                assert(receiver.poll().revoked && !live.snapshot().request);
                live.observe(old);
                assert(!live.snapshot().request && !live.publish(first, old));
            }

            const auto next = exchange(stream == fresh_monitor ? 9 : stream == reconnect ? 17 : 25);
            assert(next.connection == (stream == reconnect ? 2 : 1));
            auto m = cast_measurement(instance, ivc, later);

            if (stream == reconnect && instance == b) {
                for (auto &probe : m.history["navigation"]["samples"]) {
                    if (probe.at("value") == navigation_test::processes()) {
                        probe["value"] =
                                "owner 77 10004 start_ticks 123\nowner 44 10001 start_ticks 42\n";
                    }
                }

                m.ivicast.value().subscriber_start = 42;
                assert(admission_from_measurement(m));
            }

            const bool accepted = live.publish(m, next);
            const auto update = receiver.poll();
            std::cerr << name << " generation=" << m.history.at("link").at("generation")
                      << " connection=" << next.connection << " key=" << bool(m.ivicast)
                      << " publish=" << accepted << " frame=" << update.frame << '\n';
            assert(accepted == update.frame && accepted == allowed);

            if (accepted) {
                live.observe(relay.event(stream == reconnect ? 27 : 35));
                assert(receiver.poll().revoked && !live.snapshot().request);
            }
        }
        std::filesystem::remove(path);
    }
}

static void stream_sessions() {
    const auto path =
            std::filesystem::current_path() /
            ("proof-" + std::to_string(ReadClock::now().time_since_epoch().count()) + ".bin");
    const std::string a = "first", b = "second";
    bool correct = true;
    auto check = [&](const char *name, unsigned connections, unsigned ivc, bool restart,
                     bool expected) {
        LiveNavigation live(path, "session", 2);
        std::optional<graphics::ScreenNavigationFeed> receiver(std::in_place, path);
        CastFixture relay;
        auto show = [&](unsigned event) {
            relay.open();
            relay.sync();
            relay.ready();
            auto signal = relay.event(event);
            assert(signal.request);
            live.observe(signal);

            return signal;
        };
        auto beat = [&](unsigned event) {
            relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
            relay.packet(true, 16, {10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13});
            live.observe(relay.event(event));
        };
        auto trial = [&](unsigned n, unsigned generation, const std::string &instance, bool later) {
            const unsigned start = 1 + 8 * n;
            const auto first = show(start);
            assert(first.connection == n);
            auto m = cast_measurement(instance, generation, later);
            // Same endpoint, byte-identical exchanges, different handshakes. A static transcript
            // cannot establish ownership. Only the next drained round trip can.
            auto probe = [&](unsigned tx, unsigned rx, unsigned empty, unsigned drains) {
                m.history["stream_v1"] = m.history["navigation"]["stream_after"] =
                        Json::array({0xac106415u, 0x1234u, 33u, 49u, tx, rx, empty, drains});
                m.first = frame(m.first.bytes);
                const bool ok = live.publish(m, live.snapshot());
                assert(ok == receiver->poll().frame);

                return ok;
            };
            const bool premature = probe(9, 11, 0, 2);
            beat(start);
            const bool stale = probe(9, 11, 0, 2);
            const bool drained = probe(58, 44, 3, 4);
            std::cerr << name << " generation=" << generation << " connection=" << n
                      << " premature=" << premature << " stale=" << stale << " frame=" << drained
                      << '\n';
            correct &= !premature && !stale && drained == (n < connections || expected);

            if (drained) {
                const auto accepted = live.snapshot();

                for (bool qnx : {true, false}) {
                    relay.sequence[qnx] -= qnx ? 11 : 9;

                    if (qnx) {
                        relay.packet(true, 16, {10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13});
                    } else {
                        relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
                    }

                    live.observe(relay.event(start));
                    assert(live.snapshot() == accepted && !receiver->poll().revoked);
                }
            }

            if (n == connections && drained && !later) {
                live.observe(relay.event(start + 10)); // STOP
                assert(receiver->poll().revoked && !live.snapshot().request);
                const auto next = show(start + 16);
                auto again = [&](const std::string &owner, bool fresh, unsigned boundary) {
                    auto after = cast_measurement(owner, generation, fresh);
                    after.history["stream_v1"] = after.history["navigation"]["stream_after"] =
                            Json::array({0xac106415u, 0x1234u, boundary, 98u, 58u, 44u, 3u, 6u});
                    const bool ok = live.publish(after, next);
                    assert(ok == receiver->poll().frame);

                    return ok;
                };
                assert(!again(instance, false, 66));
                assert(!again(instance, true, 33));
                assert(!again(a, true, 66));
                assert(again(instance, true, 66));
                relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
                relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
                live.observe(relay.event(start + 16));
                assert(!live.snapshot().request && receiver->poll().revoked);
                std::cerr
                        << "stream STOP: replay, old-boundary and retired source refused; new-show passed; ambiguous revoked\n";
            }

            if (n != connections) {
                relay.packet(false, 17, {});
                live.observe(relay.event(start));
                assert(!live.snapshot().request && !receiver->poll().frame);
                relay.connect();
            }
        };

        if (connections > 1) {
            trial(1, 1, a, false);
        }

        if (connections > 2) {
            trial(2, 1, b, false);
        }

        trial(connections, ivc, restart ? b : a, ivc > 1);
        receiver.reset();
        live.close();
        assert(!std::filesystem::exists(path));
    };

    check("java", 2, 1, true, true);
    check("reconnect", 3, 2, true, true);
    check("qnx", 1, 2, false, true);
    check("reuse", 2, 1, false, false);
    assert(correct);
}

static void delayed_heartbeat() {
    CastFixture relay;

    relay.open();
    relay.ready();
    auto ping = [&] {
        relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
    };
    auto pong = [&] {
        relay.packet(true, 16, {10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13});
    };
    auto advance = [&](unsigned ms) {
        for (unsigned n = 0; n < ms; n += 100) {
            relay.now += std::chrono::milliseconds(100);
            assert(relay.event(9).connection == 1);
        }
    };
    assert(relay.event(9).trip.ping);
    ping();
    const auto first = relay.sequence[0];
    advance(1000);
    ping();
    advance(200);
    relay.forced_ack = first;
    pong();
    assert(!relay.event(9).trip.ping);
    const auto debt = relay;

    for (int n = 0; n < 6; ++n) {
        advance(1000);
        ping();
        pong();
        assert(!relay.event(9).trip.ping); // One lost reply never ages out.
    }

    relay = debt;
    relay.forced_ack = first;
    pong(); // The final ACK does not cover the second send.
    ping();
    pong();
    assert(!relay.event(9).trip.ping);
    relay = debt;
    pong();
    assert(!relay.event(9).trip.ping);
    advance(800);
    ping();
    pong();
    assert(relay.event(9).trip.ping);
    pong(); // Same payload at a new SEQ is an unsolicited application reply.
    ping();
    pong();
    assert(!relay.event(9).trip.ping);
}

static void tcp_close_after_reconnect() {
    for (bool qnx : {false, true}) {
        for (unsigned flags : {17u, 20u, 4u}) {
            CastFixture flow;
            const auto previous = flow.client_port++;
            flow.connect();
            flow.client_port = previous;
            flow.packet(qnx, flags, {});
            ++flow.client_port;
            flow.open();
            flow.sync();
            flow.ready(43, true, true);
            assert(!flow.event(9).request);
            flow.packet(true, 16, {});
            const auto active = flow.event(9);
            assert(active.request && active.connection == 2 &&
                   active.stream.port == flow.client_port);
            flow.packet(qnx, flags, {});
            assert(!flow.event(9).request);
            flow.open();
            flow.ready();
            assert(!flow.event(17).request);
        }
    }
}

static void tcp_retransmissions() {
    const std::vector<std::uint8_t> ping{10, 16, 0, 0, 2, 0x67, 1, 0, 13};
    const std::vector<std::uint8_t> pong{10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13};
    CastFixture f;

    f.sequence[0] = UINT32_MAX - 33;
    f.sequence[1] = UINT32_MAX - 37;
    f.connect();
    f.open();
    f.ready(43, false);
    // Re-segmented request with an updated ACK must not acknowledge readyToShow.
    f.sequence[1] -= 22;
    f.packet(true, 16, CastFixture::request());
    assert(!f.event(9).request);
    f.packet(true, 16, {});
    assert(f.event(9).request);
    f.packet(false, 16, ping);
    f.packet(true, 16, pong);
    const auto first = f.event(9);
    assert(first.trip.ping == 38 && first.trip.pong == 44);

    for (bool qnx : {false, true}) {
        const auto &data = qnx ? pong : ping;
        const auto size = static_cast<unsigned>(data.size());
        assert(f.sequence[qnx] < size); // The replay straddles the 32-bit wrap.
        auto bad = [&](unsigned back, unsigned flags, bool conflict) {
            auto copy = f;
            copy.sequence[qnx] -= back;
            auto payload = data;

            if (conflict) {
                payload.back() ^= 1;
            }

            copy.packet(qnx, flags, payload);
            assert(!copy.event(9).request);
        };
        bad(size, 16, true);
        auto overlap = f;
        overlap.sequence[qnx] -= size;
        auto extended = data;
        extended.push_back(10); // Even a matching prefix cannot introduce a new byte.
        overlap.packet(qnx, 16, extended);
        assert(!overlap.event(9).request);
        bad(UINT32_MAX, 16, false);
        bad(size, 17, false);
        bad(size, 20, false);
        auto old = f;
        old.connect();
        old.open();
        old.ready();
        assert(old.event(17).request);
        old.sequence[qnx] = f.sequence[qnx] - size;
        old.packet(qnx, 16, data);
        assert(!old.event(17).request);
        auto evicted = f;

        for (int i = 0; i < 20; ++i) {
            evicted.packet(false, 16, ping);
            evicted.packet(true, 16, pong);
        }

        const auto recent = evicted.event(9);
        assert(recent.request);
        evicted.sequence[qnx] -= size;
        evicted.packet(qnx, 16, data);
        assert(evicted.event(9) == recent);
        evicted.sequence[qnx] = f.sequence[qnx] - size;
        evicted.packet(qnx, 16, data);
        assert(!evicted.event(9).request);
        f.sequence[qnx] -= size;
        f.packet(qnx, 16, data);
        assert(f.event(9) == first);
    }

    auto idle = f;

    for (int i = 0; i < 35; ++i) {
        idle.now += std::chrono::milliseconds(100);
        idle.sequence[1] -= 11;
        idle.packet(true, 16, pong);
        assert(bool(idle.event(9).request) == (i < 34));
    }

    f.packet(false, 16, ping);
    f.sequence[1] -= 11;
    f.packet(true, 16, pong); // Old payload with a new ACK cannot settle the pending ping.
    assert(f.event(9) == first);
    f.packet(true, 16, pong);
    const auto next = f.event(9);
    assert(next.trip.ping == 47 && next.trip.pong == 55 && next.recovery == first.recovery);
    f.packet(true, 16, pong);
    assert(!f.event(9).trip.ping); // An unsolicited application reply is not a TCP repeat.
}

int main() try {
    tcp_close_after_reconnect();
    tcp_retransmissions();
    delayed_heartbeat();
    cast_sessions();
    stream_sessions();
    replay_navigation();
    replay_surface_pair();
    {
        // The entire after-fence plus Android residence must fit in the same 250 ms.
        auto m = Measured::make().all;
        const auto reply = media::navigation_reply(m.first.bytes);
        assert(reply);
        const auto edge = m.first.start + admission_max_age - std::chrono::nanoseconds(60);
        assert(admission_fresh(m.first, *reply, edge - std::chrono::nanoseconds(1)));
        assert(!admission_fresh(m.first, *reply, edge));
        m.first.start -= std::chrono::milliseconds(251);
        assert(!admission_from_measurement(m));
        m.first = frame(frame_bytes(1, 3, 1, 200, 250000200));
        assert(!admission_from_measurement(m));
        m = Measured::make().all;
        m.ivicast.reset();
        assert(!admission_from_measurement(m));
        m = Measured::make().all;
        m.ivicast.value().show++;
        assert(!admission_from_measurement(m));

        for (auto field : {"FLAG_PRIVATE", "FLAG_OWN_CONTENT_ONLY", "type VIRTUAL", "state ON",
                           "layerStack 23", "uid 10001", "displayId 9", "mOverrideDisplayInfo"}) {
            m = Measured::make().all;
            auto &value = m.history["navigation"]["samples"][4]["value"].get_ref<std::string &>();
            value.replace(value.find(field), 1, "?");
            assert(!admission_from_measurement(m));
        }

        for (auto field : {"rootTaskId=41", "0xabc", "HAS_DRAWN", "mLastHidden=false"}) {
            m = Measured::make().all;
            auto &value = m.history["navigation"]["samples"][3]["value"].get_ref<std::string &>();
            value.replace(value.find(field), 1, "?");
            assert(!admission_from_measurement(m));
        }
    }
    {
        auto measured = Measured::make().all;
        measured.history = StorageFixture::make(NavigationView::full, "1920 x 720").projection;
        std::string pixels(1920 * 720 * 4, '\xff');
        pixels[0] = '\n';
        pixels[1] = '\0';
        measured.first = frame("1 3 43 4 44 10001 4 7 2 11 9 1920 720 101 1 200 260\n" + pixels);
        measured.next = frame("1 3 43 4 44 10001 4 7 2 11 9 1920 720 101 2 300 320\n" + pixels);
        const auto binding = admission_from_measurement(measured);

        if (!binding || binding->geometry.stride_bytes != 7680) {
            std::cerr << "1920x720 admission rejected: " << pixels.size() << " RGBA bytes\n";

            return 1;
        }

        measured.next.bytes.push_back('x');
        assert(!admission_from_measurement(measured));
        measured.next.bytes.resize(measured.next.bytes.size() - 2);
        assert(!admission_from_measurement(measured));
    }
    {
        auto body = frame_bytes(1, 3, 1, 200, 260);
        body.insert(0, media::navigation_header_limit - body.find('\n'), '0');
        assert(media::navigation_reply(body));
        assert(!media::navigation_reply("0" + body));
        assert(!media::navigation_reply("1 2 3"));

        for (const auto &field : {"0 2", "4097 1", "4096 4096", "18446744073709551616 1"}) {
            assert(!media::navigation_reply(std::string("1 3 43 4 44 10001 4 7 2 11 9 ") + field +
                                            " 101 1 200 260\n"));
        }

        for (auto later : {frame_bytes(1, 3, 1, 300, 320), frame_bytes(1, 3, 2, 200, 320),
                           frame_bytes(1, 3, 2, 300, 299), frame_bytes(1, 3, 2, 300, 320, 254)}) {
            auto measured = Measured::make().all;
            measured.next = frame(std::move(later));
            assert(!admission_from_measurement(measured));
        }
    }

    // Launch the reader before any measurement. Offer the real first reply only
    // once; later samples have an unverified public snapshot, not a saved flag.
    for (auto view : {NavigationView::full, NavigationView::small}) {
        const auto path = std::filesystem::current_path() /
                          ("test-feed-" +
                           std::to_string(ReadClock::now().time_since_epoch().count()) + ".bin");
        {
            NavigationGeneration generation(path, "session", 2);
            graphics::ScreenNavigationFeed feed(path);
            assert(!feed.poll().show);
            auto m = Measured::make().all;
            const auto snapshot = StorageFixture::make(view, "1920 x 720").projection;
            m.ivicast.value().view = view;
            auto sample = [&](unsigned number) {
                m.history = snapshot;
                std::string rows(1920 * 720 * 4, '\xff');
                rows[0] = static_cast<char>(number);
                m.first = frame("1 3 43 " + std::to_string(static_cast<unsigned>(view)) +
                                " 44 10001 4 7 2 11 9 1920 720 101 " + std::to_string(number) +
                                " " + std::to_string(200 + number) + " 260\n" + rows);
            };
            sample(1);
            m.screen.session = "foreign";
            assert(!generation.update(m) && !feed.poll().frame);
            m.screen.session = "session";
            m.screen.qnx_generation = 1;
            assert(!generation.update(m) && !feed.poll().frame);
            m.screen.qnx_generation = 2;
            assert(generation.update(m));
            const auto initial = feed.poll();
            assert(initial.show && initial.frame && initial.show->key.view == view);
            auto check = [&](unsigned number) {
                return initial.show->source->with_current(
                        initial.show->key, initial.show->producer_now_ns, [&](const auto &image) {
                            return image.number == number && image.pixels[0] == number &&
                                   image.pixels.size() == 5529600 && image.read == m.first.read;
                        });
            };
            assert(check(1));
            sample(2);
            assert(generation.update(m));
            const auto changed = feed.poll();
            assert(changed.frame && !changed.show && check(2));
            sample(3);

            if (view == NavigationView::small) {
                m.history["navigation"]["presentation_after"].push_back(
                        "event=7 mono_ns=110 cancel");
            } else {
                m.history["navigation"]["link_after"]["state"] = "disconnected";
            }

            assert(!generation.update(m) && !generation.binding() && feed.poll().revoked);
            sample(4);
            assert(!generation.update(m) && !feed.poll().frame);
        }
        std::filesystem::remove(path);
    }

    // The unadmitted measured path: a complete contiguous exchange, a first
    // and a later opaque buffer of the same identity admit automatically.
    {
        Measured measured = Measured::make();
        measured.all.next = frame(frame_bytes(1, 3, 2, 300, 320));
        NavigationBinding bound;

        if (!admits(measured.all, bound)) {
            assert(!"first and later buffers must admit");
        }

        media::NavigationSource source;
        assert(source.bind(bound));
        assert(bound.key.screen_pid == 60 && bound.key.screen_incarnation == 5 &&
               bound.key.screen_nonce == "99" && bound.key.qnx_boot == "qnxboot");
        assert(bound.geometry.width == 2 && bound.geometry.height == 2 &&
               bound.geometry.stride_bytes == 8);
        assert(bound.verified_screen_alpha && bound.isolated_instrument_surface && bound.nav &&
               bound.ivicast);
        assert(bound.opened <= ReadClock::now() && bound.opened > ReadClock::time_point{});
        // The written record must load back as the same admission.
        const Json record = navigation_admission_json(bound, "service", "u0", "q0");
        const auto reloaded = NavigationAdmission::parse(record);
        assert(reloaded && reloaded->binding == bound && reloaded->instance == "service");
        assert(reloaded->u == "u0" && reloaded->q == "q0");
    }

    // A single fresh buffer with no later one is the receiver hold state and
    // still measures; the empty second reply changes nothing.
    {
        Measured measured = Measured::make();
        NavigationBinding bound;
        assert(admits(measured.all, bound));
    }

    // Substitution: a later buffer of another show never admits.
    {
        Measured measured = Measured::make();
        measured.all.next = frame(frame_bytes(1, 4, 2, 300, 320));
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // Tampering with the measured rows: one transparent pixel invalidates the
    // verified screen alpha and the whole admission.
    {
        Measured measured = Measured::make();
        measured.all.first = frame(frame_bytes(1, 3, 1, 200, 260, 254));
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // A truncated stream: a header without its complete rows never admits.
    {
        Measured measured = Measured::make();
        std::string partial = frame_bytes(1, 3, 1, 200, 260);
        partial.resize(partial.size() - 4);
        measured.all.first = frame(std::move(partial));
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // Without the video input of the adapter fact: the stock history keeps the IVCD exchange
    // identity of the subscriber, but the private channel carries no measured frame, so no
    // admission of a show exists.
    {
        Measured measured = Measured::make();
        measured.all.first.bytes.clear();
        measured.all.next.bytes.clear();
        assert(!measured.all.history.at("presentation").empty());
        assert(measured.all.history.at("navigation").contains("candidate"));
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // A stale session: the history of another source instance never admits.
    {
        Measured measured = Measured::make();
        measured.all.instance = "other-service";
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // A cancelled exchange: the records no longer end at the submitted receipt,
    // so the stock binding rules refuse the measured candidate.
    {
        Measured measured = Measured::make();
        Json &records = measured.all.history.at("presentation");
        records.push_back("event=7 mono_ns=110 cancel ivc=1 show=3 seq8=43 "
                          "category=qg.car.cluster.NAVI_FULL sub=4 pid=44 uid=10001");
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // A substituted surface: the probes describe another owner than the window
    // identity the records and header carry.
    {
        Measured measured = Measured::make();
        measured.all.history.at("navigation").at("candidate")["pid"] = 78;
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // A foreign display in the header: the exchange names a display the probes
    // never observed, so the identity does not bind.
    {
        Measured measured = Measured::make();
        measured.all.first = frame(frame_bytes(1, 3, 1, 200, 260, 255, 8));
        NavigationBinding bound;
        assert(!admits(measured.all, bound));
    }

    // Two modes: the small-view exchange admits with its own category and view.
    {
        Measured measured = Measured::make();
        const StorageFixture small = StorageFixture::make(NavigationView::small);
        measured.all.history = small.projection;
        measured.all.ivicast.value().view = NavigationView::small;
        measured.all.history["session_id"] = "session";
        measured.all.first = frame("1 3 43 1 44 10001 4 7 2 11 9 2 2 101 1 200 260\n"
                                   "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff"
                                   "\xff\xff\xff\xff");
        measured.all.next = {};
        NavigationBinding bound;
        assert(admits(measured.all, bound));
        assert(bound.key.view == NavigationView::small);
        assert(bound.key.seq8 == 43);
    }

    std::cout << "navigation_admission ok\n";

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

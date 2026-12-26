#include "navigation_admission.hpp"
#include "graphics/screen_navigation_feed.hpp"
#include "navigation_test_fixture.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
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

int main() try {
    replay_navigation();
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

#include "can_observation.hpp"
#include "graphics/screen_navigation_feed.hpp"
#include "ivicast_fixture.hpp"
#include "ivicast_log.hpp"
#include "navigation_live.hpp"
#include "navigation_observation.hpp"
#include "navigation_test_fixture.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <stop_token>
using namespace voyemu;

static void cast_exchange() {
    auto exchange = [](const auto &request, const auto &receipt) {
        CastFixture f;
        f.packet(true, 16, request);
        f.sync();
        f.packet(false, 16, receipt);
        f.packet(true, 16, {});

        return f.event(9);
    };
    const auto request = CastFixture::request(), receipt = CastFixture::receipt();

    for (auto view : {1, 4}) {
        auto show = request, reply = receipt;
        show[2] = reply[2] = 3;
        show[8] = reply[8] = static_cast<std::uint8_t>(view);
        const auto result = exchange(show, reply);
        assert(result.request && result.sequence == 3 && result.view == show[8]);
    }

    // Valid IVC framing, wrong size for this direction. Neither size is a minimum.
    auto resized = [](auto bytes, unsigned size) {
        bytes.pop_back();
        bytes.resize(size - 1);
        bytes.push_back(13);
        bytes[4] = static_cast<std::uint8_t>(size - 7);

        return bytes;
    };

    for (auto size : {20u, 21u, 23u}) {
        assert(!exchange(resized(request, size), receipt).request);
    }

    for (auto size : {19u, 21u, 22u}) {
        assert(!exchange(request, resized(receipt, size)).request);
    }

    // Wrong direction, close, ignored request, other view or broken terminator.
    for (auto [index, value] : {std::pair{1, 16}, {6, 2}, {7, 1}, {8, 2}, {21, 0}}) {
        auto bad = request;
        bad[index] = static_cast<std::uint8_t>(value);
        assert(!exchange(bad, receipt).request);
    }

    for (auto [index, value] : {std::pair{1, 32}, {2, 42}, {8, 1}, {11, 2}, {18, 1}, {19, 0}}) {
        auto bad = receipt;
        bad[index] = static_cast<std::uint8_t>(value);
        assert(!exchange(request, bad).request);
    }

    for (const auto peer : {CastPeer::tap, CastPeer::dedicated}) {
        const auto other = peer == CastPeer::tap ? CastPeer::dedicated : CastPeer::tap;
        CastFixture isolated;
        isolated.monitor.select(peer);
        isolated.remote = other;
        isolated.connect();
        isolated.open();
        isolated.ready();
        assert(!isolated.event(9).request);
        isolated.event(19);
        isolated.remote = peer;
        isolated.connect();
        isolated.open();
        isolated.ready();
        assert(isolated.event(25).request);
        isolated.monitor.select(peer);
        assert(isolated.event(25).request);
        isolated.monitor.select(other);
        assert(!isolated.event(25).request);
    }

    CastFixture foreign;
    foreign.open();
    foreign.ready();
    ++foreign.page[1];
    assert(!foreign.event(9).request);
}

namespace {
std::array<CastTrace::Channel, 128> transitions;
std::size_t count{};

void capture(std::uint64_t request, std::string_view stage, std::string_view state) noexcept {
    assert(count < transitions.size());
    auto &entry = transitions[count];
    // The receiver owns copies of both texts independently of the trace.
    entry.stage = std::string(stage);
    entry.state = std::string(state);
    entry.ordinal = request;
    ++count;
}

bool seen(std::uint64_t request, std::string_view stage, std::string_view state) {
    for (std::size_t i = 0; i < count; ++i) {
        const auto &entry = transitions[i];

        if (entry.ordinal == request && std::string_view(entry.stage) == stage &&
            std::string_view(entry.state) == state) {
            return true;
        }
    }

    return false;
}

void cast_diagnostics() {
    IviCastMonitor missing(capture);
    const auto now = CastFixture::Clock::now();

    assert(!missing.current(1, now).request);
    assert(seen(0, "qivi", "unseen") && seen(0, "gate", "show_unseen"));
    assert(!seen(0, "flag7", "reject"));

    count = 0;
    CastFixture f({}, capture);
    assert(seen(0, "qivi", "seen"));
    auto ignored = CastFixture::request();
    ignored[7] = 1;
    f.packet(true, 16, ignored);
    f.ready();
    assert(!f.event(0).request && seen(1, "flag7", "reject"));
    assert(seen(1, "receipt", "unarmed20") && !seen(1, "seq", "match"));
    f.open();
    f.ready(44);
    assert(!f.event(0).request && seen(2, "seq", "mismatch"));
    assert(seen(2, "gate", "invalid_reply") && !seen(2, "ack", "covered"));
    f.open();
    assert(!f.event(0).request && seen(3, "gate", "wait_reply"));
    f.sync();
    f.ready(43, true, true);
    assert(!f.event(0).request && seen(3, "receipt", "sync20"));
    assert(seen(3, "ack", "not_covered") && seen(3, "gate", "wait_ack"));
    f.packet(true, 16, {});
    assert(!f.event(0).request && seen(3, "gate", "wait_start"));
    assert(f.event(9).request == 3 && seen(3, "start", "nav"));
    assert(seen(3, "heartbeat", "fresh") && seen(3, "gate", "available"));
    const auto stable = count;

    for (unsigned i = 0; i < 100; ++i) {
        assert(f.event(9).request == 3);
    }

    assert(count == stable);
    auto stale = f;
    stale.now += std::chrono::milliseconds(250);
    stale.sample();
    assert(!stale.event(9).request && seen(3, "heartbeat", "stale"));
    f.monitor.announce("QIVI 40001000 18 99");
    assert(!f.event(9).request && seen(3, "qivi", "duplicate"));
}

void pull_result_diagnostics() {
    assert(navigation_pull_result_state("", false) == "published");
    assert(navigation_pull_result_state("android_not_ready", false) == "android_not_ready");
    assert(navigation_pull_result_state("no_owner", false) == "no_owner");
    assert(navigation_pull_result_state("revoked.inactive", false) == "revoked.inactive");
    assert(navigation_pull_result_state("revoked.inactive", true) == "binding_lost");
    assert(navigation_pull_result_state("revoked.surface", true) == "binding_lost");
    assert(navigation_pull_result_state("failed", false) == "failed");

    count = 0;
    CastTrace trace;
    trace.sink = capture;
    trace.change(trace.pull, 3, "enter");
    navigation_pull_result(trace, 3, "android_not_ready", false);
    assert(seen(3, "pull", "enter") && seen(3, "result", "android_not_ready"));
    auto stable = count;

    for (unsigned i = 0; i < 100; ++i) {
        trace.change(trace.pull, 3, "enter");
        navigation_pull_result(trace, 3, "android_not_ready", false);
    }

    assert(count == stable); // results use their own dedup channel

    navigation_pull_result(trace, 3, "", false);
    ++stable;
    assert(seen(3, "result", "published") && count == stable);
    navigation_pull_result(trace, 3, "no_owner", false);
    ++stable;
    assert(seen(3, "result", "no_owner") && count == stable);

    for (unsigned i = 0; i < 100; ++i) {
        trace.change(trace.pull, 3, "enter");
        navigation_pull_result(trace, 3, "no_owner", false);
    }

    assert(count == stable);
    navigation_pull_result(trace, 3, "", false);
    ++stable;
    assert(seen(3, "result", "published") && count == stable);
    navigation_pull_result(trace, 3, "revoked.inactive", false);
    ++stable;
    assert(seen(3, "result", "revoked.inactive") && count == stable);

    for (unsigned i = 0; i < 100; ++i) {
        trace.change(trace.pull, 3, "enter");
        navigation_pull_result(trace, 3, "revoked.inactive", false);
    }

    assert(count == stable);
    navigation_pull_result(trace, 3, "revoked.surface", true);
    ++stable;
    assert(seen(3, "result", "binding_lost") && count == stable);
    navigation_pull_result(trace, 3, "revoked.inactive", true);
    assert(count == stable);
    navigation_pull_result(trace, 4, "revoked.inactive", false);
    ++stable;
    assert(seen(4, "result", "revoked.inactive") && count == stable);
    assert(!seen(4, "result", "mismatch"));
    navigation_pull_result(trace, 4, "failed", false);
    ++stable;
    assert(seen(4, "result", "failed") && count == stable);

    trace.change(trace.pull, 7, "shared");
    navigation_pull_result(trace, 7, "shared", false);
    assert(count == stable + 2);
    trace.change(trace.pull, 7, "shared");
    navigation_pull_result(trace, 7, "shared", false);
    assert(count == stable + 2);

    CastTrace quiet;
    quiet.change(quiet.pull, 9, "enter");
    navigation_pull_result(quiet, 9, "no_owner", false);
    assert(count == stable + 2);

    {
        CastTrace owned;
        owned.sink = capture;
        count = 0;
        // Equal reasons in independent temporary strings must not retain or compare a stale view.
        navigation_pull_result(owned, 11, std::string("result.alpha"), false);
        navigation_pull_result(owned, 11, std::string("result.alpha"), false);
        assert(count == 1 && seen(11, "result", "result.alpha"));
        navigation_pull_result(owned, 11, std::string("result.beta"), false);
        assert(count == 2 && transitions[0].state == "result.alpha");
        navigation_pull_result(owned, 11, std::string("result.alpha"), false);
        assert(count == 3);
        assert(transitions[0].ordinal == 11 && transitions[0].stage == "result" &&
               transitions[0].state == "result.alpha");
        assert(transitions[1].ordinal == 11 && transitions[1].state == "result.beta");
        assert(transitions[2].ordinal == 11 && transitions[2].state == "result.alpha");
        navigation_pull_result(owned, 12, std::string("result.alpha"), false);
        assert(count == 4 && transitions[3].ordinal == 12 &&
               transitions[3].state == "result.alpha" && transitions[0].state == "result.alpha");
    }
    {
        CastTrace silent;
        const auto before = count;
        navigation_pull_result(silent, 13, std::string("result.alpha"), false);
        navigation_pull_result(silent, 13, std::string("result.beta"), false);
        assert(count == before && silent.result.ordinal == 0 && silent.result.state.empty());
    }
}
} // namespace

int main() try {
    cast_exchange();
    cast_diagnostics();
    pull_result_diagnostics();
    {
        CastFixture f;
        assert(!f.event(9).request); // old START must not authorize another show
        f.open();
        auto wrong = f;
        wrong.ready(44);
        assert(!wrong.event(17).request);
        f.sync();
        auto no_ack = f;
        no_ack.ready(43, false);
        assert(!no_ack.event(17).request);
        assert(!no_ack.event(27).request); // STOP before the delayed ACK
        no_ack.packet(true, 16, {});
        assert(!no_ack.event(27).request);
        auto partial = f;
        // A QNX ACK that covers only the first 10 of the 20 readyToShow
        // bytes never authorizes the show.
        partial.ready(43, true, true);
        assert(!partial.event(17).request);
        // The retransmission completes the acknowledgement of the current NAV.
        partial.packet(true, 16, {});
        assert(partial.event(17).request);
        f.ready();
        assert(!f.event(9).request);
        assert(f.event(17).request);
        auto gap = f;
        ++gap.sequence[0];
        gap.ready();
        assert(!gap.event(17).request);
        auto lost = f;

        for (unsigned i = 0; i < 35; ++i) {
            lost.now += std::chrono::milliseconds(100);
            assert(bool(lost.event(17).request) == (i < 34));
        }

        auto repeat = f;
        repeat.open();
        repeat.ready();
        assert(!repeat.event(17).request);
        assert(repeat.event(25).request == 2);
        auto duplicate = f;
        duplicate.monitor.announce("QIVI 40001000 18 99");
        assert(!duplicate.event(17).request);

        // 18 is NightView: the instrument takes the surface back.
        for (auto value : {18u, 24u, 25u, 26u, 27u, 33u, 9u}) {
            auto other = f;
            assert(!other.event(value).request);
        }

        auto stale = f;
        stale.now += std::chrono::milliseconds(250);
        stale.sample();
        assert(!stale.event(17).request);
        auto changed = f;
        ++changed.page[2];
        assert(!changed.event(17).request);
        f.packet(false, 17, {});
        assert(!f.event(17).request);
    }
    const std::string boot = "aaaaaaaa-1111-2222-3333-444444444444";
    const CanGuestIdentity identity{std::string(32, 'a'), "owned-avd", "", false};
    {
        const Json history{{"session_id", identity.session_id},
                           {"guest_boot_id", boot},
                           {"android_pid", 22},
                           {"android_incarnation", "123"},
                           {"android_generation", 7},
                           {"guest_nonce_sha256", "nonce-digest"},
                           {"cluster_alive", true},
                           {"cluster_pid", 23},
                           {"cluster_incarnation", "456"},
                           {"cluster_generation", 8},
                           {"graphics_incarnations_sha256", "producer-digest"},
                           {"serial_port", 5554},
                           {"grpc_port", 8554}};
        const Json descriptor{{"session_id", identity.session_id},
                              {"vm_pid", 22},
                              {"serial_port", 5554},
                              {"grpc_port", 8554}};
        auto live = history;
        live.erase("guest_boot_id");
        live["boot_id"] = boot;
        assert(navigation_inventory_current(history, live, descriptor));

        for (const auto &[key, value] : live.items()) {
            auto changed = live;
            changed[key] = value.is_boolean()  ? Json(false)
                           : value.is_string() ? Json("other")
                                               : Json(91);
            assert(!navigation_inventory_current(history, changed, descriptor));
        }

        for (const auto &[key, value] : descriptor.items()) {
            auto changed = descriptor;
            changed[key] = value.is_string() ? Json("other") : Json(91);
            assert(!navigation_inventory_current(history, live, changed));
        }

        live.erase("android_incarnation");
        assert(!navigation_inventory_current(history, live, descriptor));
    }
    const Json query{{"schema", 1},
                     {"states", Json::array({"IVI_SOC_MODESET", "HUM_VSP_FUNCTION_SW"})},
                     {"limit", 8}};
    unsigned calls = 0, queries = 0, boots = 0;
    bool foreign = false, changed = false, timed_out = false, bad_boot = false;
    CanGuestRunner runner = [&](const std::vector<std::string> &args, int left) {
        ++calls;
        assert(left > 0 && left <= 1000);

        if (timed_out) {
            return ProcessResult{-1, "", true};
        }

        if (args == std::vector<std::string>{"shell", "getprop", "qemu.voyemu.token"}) {
            return ProcessResult{0, (foreign ? std::string(32, 'b') : identity.session_id) + "\n"};
        }

        if (args == std::vector<std::string>{"emu", "avd", "name"}) {
            return ProcessResult{0, "owned-avd\nOK\n"};
        }

        if (args == std::vector<std::string>{"shell", "cat", "/proc/sys/kernel/random/boot_id"}) {
            ++boots;

            return ProcessResult{0, bad_boot ? "unknown\n"
                                             : (changed && boots % 2 == 0
                                                        ? "bbbbbbbb-1111-2222-3333-444444444444"
                                                        : boot) +
                                                       "\n"};
        }

        assert(args.size() == 2 && args[0] == "shell");
        assert(args[1] ==
               "content call --uri content://com.voyemu.output.vehicle --method observe --arg " +
                       android_shell_quote(query.dump()));
        ++queries;

        return ProcessResult{
                0,
                "Bundle[{json={\"schema\":1,\"source\":\"android:qg.canbus\",\"status\":\"unavailable\",\"reason\":\"service-not-ready\"}}]\n"};
    };
    {
        ProcessResult failure{127,
                              "Error: Could not find class com.android.commands.content.Content\n"};
        bool detailed = false;
        try {
            collect_can_observation(query, identity, 1000, [&](const auto &, int) {
                return failure;
            });
        } catch (const std::runtime_error &e) {
            const std::string message = e.what();
            detailed = message.find("CAN_TRANSPORT_UNKNOWN:") == 0 &&
                       message.find("exit_code=127 timed_out=false") != std::string::npos &&
                       message.find("com.android.commands.content.Content") != std::string::npos;
        }

        assert(detailed);
        const auto diagnostic = can_transport_diagnostic(
                {-1, std::string(2040, 'x') + "private-token\n\033secret", true}, "private-token");
        assert(diagnostic.find("private-token") == std::string::npos);
        assert(diagnostic.find("[redacte") != std::string::npos);
        assert(diagnostic.find("timed_out=true") != std::string::npos);
        assert(diagnostic.find('\n') == std::string::npos &&
               diagnostic.find('\033') == std::string::npos);
        assert(diagnostic.size() <= 2100);
    }
    const auto result = collect_can_observation(query, identity, 1000, runner);

    assert(calls == 5 && queries == 1 && boots == 2 && result.at("status") == "unavailable");
    assert(!result.contains("values") && result.at("guest_boot_id") == boot &&
           result.at("session_id") == identity.session_id);
    {
        unsigned ipk_reads = 0;
        const Json ipk_query = {{"schema", 1}, {"limit", 4}};
        const auto ipk_runner = [&](const std::vector<std::string> &args, int) {
            if (args.size() == 2 && args[1].starts_with("content call")) {
                assert(args[1] == "content call --uri content://com.voyemu.output.vehicle --method "
                                  "ipk-history --arg " +
                                          android_shell_quote(ipk_query.dump()));
                ++ipk_reads;

                return ProcessResult{
                        0, "Bundle[{json={\"schema\":1,\"source\":\"android:qg.canbus:ipk\","
                           "\"status\":\"not-ready\"}}]\n"};
            }

            return runner(args, 1000);
        };
        const auto history = collect_ipk_history(ipk_query, identity, 1000, ipk_runner);
        assert(ipk_reads == 1 && history.at("status") == "not-ready" &&
               history.at("guest_boot_id") == boot &&
               history.at("session_id") == identity.session_id);
        bool rejected = false;

        try {
            collect_ipk_history({{"schema", 1}, {"states", Json::array()}}, identity, 1000,
                                ipk_runner);
        } catch (const std::runtime_error &error) {
            rejected = std::string(error.what()).starts_with("IPK_ARGUMENT: ");
        }

        assert(rejected && ipk_reads == 1);
    }
    {
        const Json diagnostic{{"schema", 1}, {"navigation", true}};
        CanGuestRunner unsupported = [&](const std::vector<std::string> &args,
                                         int left) -> ProcessResult {
            if (args.size() == 2 && args[1].starts_with("content call")) {
                return {0, "Error while accessing provider:com.voyemu.output.vehicle\n"
                           "java.lang.IllegalArgumentException: unknown IPK history argument\n"};
            }

            return runner(args, left);
        };
        bool unavailable = false;
        try {
            collect_ipk_history(diagnostic, identity, 1000, unsupported);
        } catch (const VoyemuError &error) {
            unavailable = error.code() == "IPK_NAVIGATION_UNSUPPORTED";
        }

        assert(unavailable);
        const std::string activity =
                "com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity";
        unsigned reads = 0;
        bool replaced = false, duplicate = false;
        std::string process = navigation_test::processes();
        const std::string sender = " sub=4 pid=44 uid=10001";
        const auto show = " ivc=1 show=3 seq8=43 category=qg.car.cluster.NAVI_FULL" + sender;
        const auto journal =
                navigation_test::journal(show, " ivc=1 seq8=43 category=qg.car.cluster.NAVI_FULL",
                                         "qg.car.cluster.NAVI_FULL");
        bool reused = false, swap_surface = false;
        Json socket;
        std::string fault, previous;
        unsigned private_reads{};
        std::string windows = navigation_test::windows();
        std::string display_size = "2 x 2";
        std::string navigation_surface_layers = navigation_test::layers();
        CanGuestRunner probes = [&](const std::vector<std::string> &args,
                                    int left) -> ProcessResult {
            if (args.size() != 2) {
                return runner(args, left);
            }

            const auto &command = args[1];

            if (command.starts_with("content call")) {
                const auto marker = command.find("\"stream_v1\":\"");

                if (marker != command.npos && socket.is_null()) {
                    return unsupported(args, left);
                }

                ++reads;
                Json reply = {
                        {"schema", 1},
                        {"status", "observed"},
                        {"source", "android:qg.canbus:ipk"},
                        {"source_instance", replaced && reads % 2 == 0 ? "new" : "service"},
                        {"boot_id", boot},
                        {"link",
                         {{"state", "connected"},
                          {"generation", 1},
                          {"reconnects", 0},
                          {"heartbeats_sent", 1},
                          {"heartbeat_replies", 1},
                          {"last_reply_age_ms", 0},
                          {"malformed", 0},
                          {"last_failure", "none"}}},
                        {"presentation", journal},
                        {"navigation_local", "local task=41" + show},
                        {"navigation_layers",
                         navigation_surface_layers + (duplicate ? navigation_surface_layers : "")},
                        {"oldest_seq", "1"},
                        {"latest_seq", "0"},
                        {"events", Json::array()},
                        {"gap", nullptr},
                        {"next_cursor",
                         {{"source_instance", replaced && reads % 2 == 0 ? "new" : "service"},
                          {"after_seq", "0"}}}};

                if (marker != command.npos) {
                    const auto challenge = command.substr(marker + 13, 32);
                    assert(challenge != previous &&
                           challenge.find_first_not_of("0123456789abcdef") == challenge.npos);
                    auto values = socket;
                    ++private_reads;

                    if (fault == "endpoint" && private_reads == 2) {
                        values[1] = 55;
                    }

                    if (fault != "missing") {
                        reply["stream_v1"] =
                                Json::array({fault == "replay" ? previous : challenge, values});
                    }

                    previous = challenge;
                }

                return {0, "Bundle[{json=" + reply.dump() + "}]\n"};
            }

            if (command.find("window windows") != command.npos &&
                command.find("dumpsys display") != command.npos) {
                assert(command.find("for p in 44") != command.npos &&
                       command.find("printf '\\036'") != command.npos);

                return {0, windows + '\036' + navigation_test::displays(display_size) + '\036' +
                                   process};
            }

            if (command.find("window windows") != command.npos) {
                return {0, windows};
            }

            if (command.find("dumpsys display") != command.npos) {
                return {0, navigation_test::displays(display_size)};
            }

            if (command.starts_with("for p")) {
                assert(command.find("in 44") != command.npos);
                auto sample = process;

                if (reused) {
                    process = "owner 77 10004 start_ticks 124\n";
                }

                return {0, sample};
            }

            return {0, ""};
        };
        auto inspect = [&] {
            return collect_ipk_history(diagnostic, identity, 1000, probes).at("navigation");
        };
        const auto sample = inspect();
        assert(sample.at("candidate").at("pid") == 77 && sample.at("sdk_channel").is_null() &&
               sample.at("attachment_verified") == false && reads == 2);
        const Json epoch{{"android_generation", 1},
                         {"cluster_generation", 2},
                         {"cluster_alive", true},
                         {"graphics_incarnations_sha256", "first"}};
        auto projection = navigation_history(identity, 1000, probes, epoch, [&] {
            return epoch;
        });
        assert(projection.at("cluster_generation") == 2 &&
               projection.at("android_generation") == 1);

        for (auto field :
             {"android_generation", "cluster_generation", "graphics_incarnations_sha256"}) {
            auto changed = epoch;
            changed[field] = 3;
            bool refused = false;
            try {
                navigation_history(identity, 1000, probes, epoch, [&] {
                    return changed;
                });
            } catch (const VoyemuError &e) {
                refused = std::string(e.what()).starts_with("CAN_STALE:");
            }

            assert(refused);
        }

        auto &evidence = projection["navigation"];
        const auto opened = media::ReadClock::now();
        media::NavigationBinding measured;
        measured.key = {identity.session_id,
                        boot,
                        "qnx",
                        1,
                        2,
                        0,
                        0,
                        0,
                        media::NavigationView::full,
                        0,
                        0,
                        0,
                        0,
                        {},
                        8,
                        9,
                        "nonce"};
        measured.geometry = {2, 2, 8, 0, media::PixelLayout::rgba8888};
        measured.region = {0, 0, 2, 2, media::ScreenAlpha::straight};
        measured.verified_screen_alpha = measured.isolated_instrument_surface = true;
        measured.opened = opened;
        measured.producer_clock = "android.nanoTime";
        measured.max_age = std::chrono::seconds(1);
        measured.ivicast = measured.nav = true;
        assert(!navigation_binding(projection, "service", measured));
        auto &key = measured.key;
        key.ivc = 1;
        key.show = 3;
        key.seq8 = 43;
        key.registration = 4;
        key.subscriber_pid = 44;
        key.subscriber_uid = 10001;
        key.subscriber_start = 12;
        key.surface = {activity,
                       navigation_test::window(),
                       activity + "#0",
                       "Cluster-Navi-Display/ImageReader",
                       77,
                       10004,
                       9,
                       123};
        measured.attachment = {key, 7, 2};
        assert(!navigation_binding(projection, "service", measured));
        evidence["attachment_verified"] = true;
        auto confirmed = navigation_binding(projection, "service", measured);
        assert(confirmed && confirmed->key.show == 3 &&
               confirmed->key.surface.logical_display == 9 &&
               confirmed->key.subscriber_start == 12);
        assert(!navigation_binding(projection, "stale", measured));
        {
            auto batch = projection;
            auto many = journal;
            auto valid_batch = [&] {
                batch["presentation"] = batch["navigation"]["presentation_after"] = many;

                return navigation_binding(batch, "service", measured).has_value();
            };
            assert(valid_batch());

            for (auto invalid :
                 {"sub=4 pid=44 uid=10001", "sub=1 pid=44 uid=10001", "sub=1 pid=77 uid=10005"}) {
                many[2] =
                        std::string(
                                "event=3 mono_ns=12 callback queued=true category=qg.car.cluster.NAVI_FULL switch=1 ") +
                        invalid;
                assert(!valid_batch());
            }

            many = journal;
            batch["navigation_local"] = "";
            assert(!valid_batch());
        }

        for (auto prefix : {"event=999 mono_ns=103", "event=5 mono_ns=1", "event=5 mono_ns=12",
                            "event=5 mono_ns=101", "event=-4 mono_ns=103", "event=5 mono_ns=103x",
                            "event=5 mono_ns=9223372036854775808", "other=4 mono_ns=103"}) {
            auto bad = journal;
            bad[4] = std::string(prefix) + " txn5 observation=7 ambiguous=true" + show;
            projection["presentation"] = evidence["presentation_after"] = bad;
            assert(!navigation_binding(projection, "service", measured));
        }

        projection["presentation"] = evidence["presentation_after"] = journal;

        for (auto name : {"virtual_display", "virtual_display_after", "windows_after", "windows"}) {
            auto bad = projection;

            for (auto &entry : bad["navigation"]["samples"]) {
                if (entry.at("probe") == name) {
                    entry["value"] = "foreign\n";
                }
            }

            assert(!navigation_binding(bad, "service", measured));
        }

        auto foreign = projection;
        foreign["navigation"]["layers_after"] = "+ BufferQueueLayer (" + activity +
                                                "#0)\nlayerStack=24\n";
        assert(!navigation_binding(foreign, "service", measured));
        auto conflict = measured;
        conflict.key.surface.channel = "foreign";
        conflict.attachment.key = conflict.key;
        assert(!navigation_binding(projection, "service", conflict));
        conflict = measured;
        conflict.attachment.key.show++;
        assert(!navigation_binding(projection, "service", conflict));
        conflict = measured;
        conflict.attachment = {};
        assert(!navigation_binding(projection, "service", conflict));
        struct PrivateChannel {
            bool current(int lease) const {
                return lease == 1;
            }

            ProcessResult read_frame(int, std::size_t, int) {
                return {0,
                        "1 3 43 4 44 10001 4 7 2 11 9 2 2 101 2 106 107\n" + std::string(16, 'A')};
            }
        } channel;
        media::NavigationSource source;
        media::NavigationPull stream(source);
        auto live = [&] {
            return std::optional{std::pair{projection, measured}};
        };
        assert(pull_navigation(stream, channel, 1, "service", live, 500));
        assert(source.latest(confirmed->key, 108, media::ReadClock::now())->pixels ==
               media::Bytes(16, 'A'));
        evidence["presentation_after"].push_back("event=7 mono_ns=109 cancel" + show);
        assert(!pull_navigation(stream, channel, 1, "service", live, 500));
        assert(!source.latest(confirmed->key, 109, media::ReadClock::now()));
        evidence["presentation_after"] = journal;
        evidence["candidate"]["logical_display"] = 10;
        assert(!navigation_binding(projection, "service", measured));

        // A lease alone never publishes video. Owner loss or STOP retires the show
        // without waiting for the next frame, even for an already mapped reader.
        {
            const auto path = std::filesystem::current_path() /
                              ("test-display-" +
                               std::to_string(media::ReadClock::now().time_since_epoch().count()) +
                               ".bin");
            LiveNavigation live_display(path, identity.session_id, 2, true);
            CastFixture relay;
            relay.open();
            relay.ready();
            auto show = relay.event(9);
            live_display.observe(show);
            {
                navi::Reader reader(path, true);
                assert(live_display.lease_display(show, 1, 22, 33));
                assert(reader.display().show == show.request && !reader.latest());
                assert(!live_display.lease_display(show, 1, 22, 34));
                assert(!reader.display().show && !live_display.lease_display(show, 1, 22, 33));
                live_display.observe(relay.event(19));
                relay.open();
                relay.ready();
                show = relay.event(25);
                live_display.observe(show);
                assert(live_display.lease_display(show, 1, 22, 34));
                live_display.observe(relay.event(35));
                assert(!reader.display().show && !live_display.lease_display(show, 1, 22, 34));
            }
            live_display.close();
        }

        // Production Session cycle and IPC receiver, synthetic ADB, TCP and RAM inputs.
        navigation_surface_layers.insert(0, "+ BufferQueueLayer (SurfaceView - " + activity +
                                                    "#0)\nlayerStack=  23\n");
        key.surface.layer = "SurfaceView - " + activity + "#0 | " + activity + "#0";

        for (std::string reason : {"Surface", "STOP", "owner", "link", "freshness", "stream"}) {
            const auto path = std::filesystem::current_path() /
                              ("test-collector-" +
                               std::to_string(media::ReadClock::now().time_since_epoch().count()) +
                               ".bin");
            {
                swap_surface = false;
                LiveNavigation generation(path, identity.session_id, 2);
                count = 0;
                CastTrace trace;
                trace.sink = reason == "STOP" ? capture : nullptr;
                CastFixture relay({}, trace.sink);
                graphics::ScreenNavigationFeed receiver(path);
                AdmissionMeasurements m;
                m.screen = {identity.session_id, "qnx", "nonce", 2, 8, 9};
                m.instance = "service";
                auto inventory = epoch;
                inventory["cluster_incarnation"] = "qnx";
                display_size = "1920 x 720";
                unsigned read_count = 0;
                bool stale_frame = false;
                struct RawAdb {
                    std::function<std::string()> read;

                    bool current(int lease) {
                        return lease == 1;
                    }
                    struct Stream {
                        std::string response;
                        struct Chunk {
                            std::string output, error_output;
                            std::optional<ProcessResult> terminal;
                            int status{};
                        };

                        void close_stdin() {}

                        Chunk poll() {
                            return {std::move(response), {}, ProcessResult{0, {}}};
                        }
                    };

                    Stream open_shell(const std::vector<std::string> &args, int left,
                                      std::size_t limit, int lease, bool separate) {
                        assert(current(lease) && separate && left > 0 && left <= 250 &&
                               limit > 5529600 &&
                               args.at(1) ==
                                       "content read --uri content://com.voyemu.output.vehicle/navigation");

                        return {read()};
                    }
                } adb{[&] {
                    const auto n = ++read_count;
                    std::string pixels(1920 * 720 * 4, '\xff');
                    pixels[4] = static_cast<char>(n);

                    if (swap_surface) {
                        windows.replace(windows.find("0xabc"), 5, "0xdef");
                    }

                    // A stale reply carries a measured guest residence of 300 ms,
                    // past the 250 ms freshness budget.
                    const std::string residence = stale_frame ? "201 300000201"
                                                              : std::to_string(200 + n) + " 300";

                    return "1 3 43 4 44 10001 4 7 2 11 9 1920 720 101 " + std::to_string(n) + " " +
                           residence + "\n" + pixels;
                }};
                auto pull = [&] {
                    windows = navigation_test::windows();
                    std::string phase;
                    auto reason = navigation_cycle(
                            generation, m, generation.pull_snapshot(trace), adb, 1, identity, 1000,
                            inventory,
                            [&] {
                                return inventory;
                            },
                            [&] {
                                return inventory.at("cluster_incarnation") == "qnx";
                            },
                            probes,
                            [](std::string_view name, auto from) {
                                if (name.starts_with("frame")) {
                                    std::cout << "fixture " << name << " us="
                                              << std::chrono::duration_cast<
                                                         std::chrono::microseconds>(
                                                         media::ReadClock::now() - from)
                                                         .count()
                                              << '\n';
                                }
                            },
                            phase);

                    if (!reason.empty()) {
                        generation.revoke();
                    }

                    return reason.empty();
                };
                assert(!pull() && !read_count && !receiver.poll().frame); // no IVICAST

                if (reason == "stream") {
                    relay.packet(false, 17, {});
                    relay.connect();
                    socket = Json::array({0xac106415u, 0x1234u, 33u, 49u, 9u, 11u, 0u, 2u});
                }

                relay.open();
                relay.sync();
                assert(!relay.event(9).request); // syncReadyState is not readyToShow
                relay.ready(43, false);
                generation.observe(relay.event(9));
                assert(!pull() && !read_count && !receiver.poll().frame);
                assert(!seen(1, "pull", "enter"));
                relay.packet(true, 16, {});
                const auto signal = relay.event(9);
                generation.observe(signal);
                duplicate = true;
                assert(!pull() && !read_count && !receiver.poll().frame);
                duplicate = false;

                if (reason == "stream") {
                    assert(signal.connection == 2);

                    for (const auto *failure : {"missing", "endpoint", "replay"}) {
                        fault = failure;
                        private_reads = 0;
                        bool stale = false;
                        try {
                            pull();
                        } catch (const VoyemuError &e) {
                            stale = e.code() == "CAN_STALE";
                        }

                        assert(stale && !receiver.poll().frame);
                    }

                    fault.clear();
                    assert(!pull() && !receiver.poll().frame);
                    relay.packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
                    relay.packet(true, 16, {10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13});
                    generation.observe(relay.event(9));
                    socket = Json::array({0xac106415u, 0x1234u, 33u, 49u, 58u, 44u, 3u, 4u});
                    read_count = 0;
                }

                assert(pull() && read_count == 1);
                const auto bound = receiver.poll();
                assert(bound.show && bound.frame);
                auto check = [&](unsigned number) {
                    return bound.show->source->with_current(
                            key, bound.show->producer_now_ns, [&](const auto &frame) {
                                return frame.number == number && frame.pixels.size() == 5529600 &&
                                       frame.pixels[4] == number;
                            });
                };
                assert(check(1));

                if (trace.sink) {
                    assert(seen(1, "show", "seen22") && seen(1, "flag7", "pass"));
                    assert(seen(1, "receipt", "seen20") && seen(1, "seq", "match"));
                    assert(seen(1, "ack", "unseen") && seen(1, "ack", "covered"));
                    assert(seen(1, "gate", "available") && seen(1, "pull", "enter"));
                } else {
                    assert(!count);
                }

                const auto before_next = count;
                assert(pull() && count == before_next && read_count == 2);
                const auto next = receiver.poll();
                assert(next.frame && !next.show && check(2));

                if (reason == "STOP") {
                    generation.observe(relay.event(19)); // STOP, no next Android read needed
                    assert(!generation.snapshot().request && read_count == 2);
                } else if (reason == "stream") {
                    relay.monitor.lost();
                    generation.observe(relay.event(9));
                    assert(!generation.snapshot().request);
                    socket = nullptr;
                } else if (reason == "link") {
                    relay.packet(false, 20, {});
                    generation.observe(relay.event(9));
                } else if (reason == "owner") {
                    inventory["graphics_incarnations_sha256"] = "replaced";
                    assert(!pull());
                } else if (reason == "freshness") {
                    stale_frame = true;
                    bool expired = false;
                    try {
                        pull();
                    } catch (const VoyemuError &e) {
                        expired = std::string(e.what()).starts_with("NAVIGATION_EXPIRED:");
                    }

                    // The reply past the 250 ms guest-residence budget is refused,
                    // never published to the Screen receiver.
                    assert(expired && read_count == 3);
                    generation.revoke();
                } else {
                    swap_surface = true;
                    assert(!pull() && read_count == 3);
                    assert(m.history.at("navigation").at("failure") == "revoked.surface");
                }

                assert(receiver.poll().revoked && !check(2));
                generation.observe(signal);
                assert(!generation.snapshot().request);
                std::cout
                        << "Session cycle -> IPC -> Screen: two different 5529600-byte frames, revoke "
                        << reason << " ok\n";
            }
            std::filesystem::remove(path);
        }

        windows = navigation_test::windows();
        display_size = "2 x 2";
        reused = true;
        assert(!inspect().contains("candidate"));
        reused = false;

        for (const auto *bad :
             {"", "unavailable\n", "owner 77 10004 start_ticks 0\n",
              "owner 77 10004 start_ticks 123x\n", "owner 77 10004 start_ticks 123",
              "owner 77 10005 start_ticks 123\n", "owner 78 10004 start_ticks 123\n",
              "owner 77 10004 start_ticks 123\nowner 77 10004 start_ticks 123\n"}) {
            process = bad;
            assert(!inspect().contains("candidate"));
        }

        process = navigation_test::processes();
        assert(sample.at("candidate").at("start_ticks") == 123);
        duplicate = true;
        assert(!inspect().contains("candidate"));
        duplicate = false;
        assert(inspect().contains("candidate"));
        replaced = true; // Only source_instance changes between the two probes.
        bool stale = false;
        try {
            inspect();
        } catch (const std::runtime_error &e) {
            stale = std::string(e.what()).starts_with("CAN_STALE:");
        }

        assert(stale);
    }
    {
        unsigned mode_reads = 0;
        const Json mode_query = {{"schema", 1}, {"limit", 8}};
        const auto mode_runner = [&](const std::vector<std::string> &args, int) {
            if (args.size() == 2 && args[1].starts_with("content call")) {
                assert(args[1] == "content call --uri content://com.voyemu.output.vehicle --method "
                                  "mode-history --arg " +
                                          android_shell_quote(mode_query.dump()));
                ++mode_reads;

                return ProcessResult{
                        0, "Bundle[{json={\"schema\":1,\"source\":\"android:qg.canbus:mode\","
                           "\"status\":\"not-ready\"}}]\n"};
            }

            return runner(args, 1000);
        };
        const auto history = collect_mode_history(mode_query, identity, 1000, mode_runner);
        assert(mode_reads == 1 && history.at("status") == "not-ready" &&
               history.at("guest_boot_id") == boot &&
               history.at("session_id") == identity.session_id);
        bool rejected = false;

        try {
            collect_mode_history({{"schema", 1}, {"limit", 257}}, identity, 1000, mode_runner);
        } catch (const std::runtime_error &error) {
            rejected = std::string(error.what()).starts_with("MODE_ARGUMENT: ");
        }

        assert(rejected && mode_reads == 1);
    }
    assert(result.at("host_interval").at("clock_id") == "host.steady:" + identity.session_id &&
           result.at("atomic_guest_state") == false);
    auto rejects = [&](const Json &request, const CanGuestIdentity &guest, int timeout,
                       const char *code) {
        bool rejected = false;
        try {
            collect_can_observation(request, guest, timeout, runner);
        } catch (const std::runtime_error &e) {
            rejected = std::string(e.what()).starts_with(code);
        }

        assert(rejected);
    };
    foreign = true;
    const auto before = queries;
    rejects(query, identity, 1000, "CAN_STALE:");
    assert(queries == before);
    foreign = false;
    changed = true;
    boots = 0;
    rejects(query, identity, 1000, "CAN_STALE:");
    changed = false;
    bad_boot = true;
    const auto before_boot_query = queries;
    rejects(query, identity, 1000, "CAN_TRANSPORT_UNKNOWN:");
    assert(queries == before_boot_query);
    bad_boot = false;
    timed_out = true;
    rejects(query, identity, 1000, "CAN_TIMEOUT_UNKNOWN:");
    timed_out = false;
    auto invalid = query;
    invalid["shell"] = "untrusted";
    const auto before_invalid = calls;
    rejects(invalid, identity, 1000, "CAN_ARGUMENT:");
    assert(calls == before_invalid);
    auto incomplete = identity;
    incomplete.session_id = "";
    rejects(query, incomplete, 1000, "CAN_ARGUMENT:");
    assert(calls == before_invalid);
    rejects(query, identity, 0, "CAN_ARGUMENT:");
    assert(calls == before_invalid);
    auto cached = identity;
    cached.resumed = true;
    cached.cached_boot_nonce = std::string(32, 'b');
    foreign = true;
    boots = 0;
    assert(collect_can_observation(query, cached, 1000, runner).at("session_id") ==
           identity.session_id);
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

#include "navigation_ipc.hpp"
#include "graphics/screen_navigation_feed.hpp"
#include "navigation_test_fixture.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

using namespace voyemu;
using media::NavigationBinding;
using media::NavigationKey;
using media::NavigationSurface;
using media::NavigationView;
using media::PixelLayout;
using media::ReadClock;

namespace {
// The stock projection of one show: the live history of the CanBus exchange
// next to its measured binding, in the shape the Session observe callback
// receives from the fixed provider.
struct Fixture {
    Json projection;
    NavigationBinding measured;

    static Fixture make(NavigationView view, std::uint64_t show = 3, std::uint64_t publication = 11,
                        unsigned owner_pid = 77, std::uint64_t ivc = 1,
                        std::uint64_t observation = 7, std::uint64_t event = 2) {
        Fixture f;
        f.projection = {{"source_instance", "service"},
                        {"session_id", "session"},
                        {"guest_boot_id", "boot"},
                        {"android_generation", 1},
                        {"cluster_generation", 2},
                        {"cluster_alive", true},
                        {"android_pid", 50},
                        {"cluster_pid", 60},
                        {"serial_port", 7000},
                        {"grpc_port", 7100},
                        {"vm_pid", 50}};
        const std::string sender = " sub=4 pid=44 uid=10001";
        const auto category = view == NavigationView::small ? "qg.car.cluster.NAVI_SMALL"
                                                            : "qg.car.cluster.NAVI_FULL";
        const std::string ivc_text = std::to_string(ivc);
        const auto show_text = " ivc=" + ivc_text + " show=" + std::to_string(show) +
                               " seq8=43 category=" + category + sender;
        const auto floor = publication + 90;
        f.projection["presentation"] = navigation_test::journal(
                show_text, " ivc=" + ivc_text + " seq8=43 category=" + category, category, floor,
                observation, event, publication);
        f.projection["link"] = {{"generation", ivc}, {"state", "connected"}};
        navigation_test::evidence(f.projection, show_text, true);
        NavigationBinding &measured = f.measured;
        measured.key = NavigationKey{
                "session",
                "boot",
                "qnx",
                1,
                2,
                ivc,
                show,
                43,
                view,
                44,
                10001,
                12,
                4,
                NavigationSurface{navigation_test::activity(), navigation_test::window(),
                                  navigation_test::activity() + "#0",
                                  "Cluster-Navi-Display/ImageReader", owner_pid, 10004, 9, 123},
                60,
                2,
                "nonce"};
        measured.geometry = {2, 2, 8, 0, PixelLayout::rgba8888};
        measured.region = {0, 0, 2, 2, media::ScreenAlpha::straight};
        measured.verified_screen_alpha = measured.isolated_instrument_surface = true;
        measured.opened = ReadClock::now() - std::chrono::milliseconds(200);
        measured.producer_clock = "android.nanoTime";
        measured.max_age = std::chrono::seconds(1);
        measured.ivicast = measured.nav = true;
        measured.attachment = {measured.key, observation, event};
        measured.receipt = {measured.key, observation, publication, event, true};
        measured.producer_floor_ns = floor;

        return f;
    }
};

// The private frame side of the stock channel contract: the same 17-field
// message with complete RGBA rows that the stock ImageReader receiver emits.
struct FrameChannel {
    int lease = 1;
    bool owner_present = true;
    std::uint64_t frame_number = 0, producer_ns = 106, producer_now = 107;
    std::uint64_t publication = 11, floor = 101;
    std::uint64_t ivc = 1, show = 3, observation = 7, event = 2;
    unsigned view = 4;
    std::string pixels;

    bool current(int value) const {
        return value == lease;
    }

    ProcessResult read_frame(int, std::size_t maximum, int) {
        if (!owner_present) {
            return {1, ""};
        }

        if (!frame_number) {
            return {0, ""}; // No new image; must never renew a previous buffer.
        }

        std::string message = std::to_string(ivc) + " " + std::to_string(show) + " 43 " +
                              std::to_string(view) + " 44 10001 4 " + std::to_string(observation) +
                              " " + std::to_string(event) + " " + std::to_string(publication) +
                              " 9 2 2 " + std::to_string(floor) + " " +
                              std::to_string(frame_number) + " " + std::to_string(producer_ns) +
                              " " + std::to_string(producer_now) + "\n" + pixels;

        if (message.size() > maximum) {
            return {1, ""};
        }

        return {0, std::move(message)};
    }
};
} // namespace

int main(int argc, char **argv) try {
    if (argc != 2) {
        std::cerr << "usage: navigation_ipc_test TMP_DIRECTORY\n";

        return 2;
    }

    const std::filesystem::path tmp = argv[1];
    std::filesystem::create_directories(tmp);
    const auto backing = tmp / "navigation-ipc-test.bin";

    // A path cannot hold a mapped backing on Windows: stale state from an interrupted run
    // is cleaned up best effort and never terminates the test that would recreate it anyway.
    std::error_code stale;
    std::filesystem::remove(backing, stale);

    // Production frame reader: shell v2 raw, a payload above the normal capture limit,
    // cancellation, diagnostics and device replacement while receiving the final chunk.
    {
        struct Transport {
            struct Chunk {
                std::string output, error_output;
                std::optional<ProcessResult> terminal;
                int status = 0;
            };
            struct Stream {
                Transport &device;
                bool closed = false;

                void close_stdin() {
                    closed = true;
                }

                Chunk poll() {
                    assert(closed);

                    if (++device.polls == 1) {
                        return {std::string(1024 * 1024, '\0'), {}, {}};
                    }

                    if (device.replaced) {
                        ++device.generation;
                    }

                    return {device.end, device.diagnostic, device.exit};
                }
            };
            int generation = 1, polls = 0;
            bool replaced = false;
            std::string end = "\r\nend", diagnostic;
            ProcessResult exit{0, {}};

            bool current(int lease) const {
                return generation == lease;
            }

            Stream open_shell(const std::vector<std::string> &args, int timeout,
                              std::size_t pending, int lease, bool separate) {
                assert(args.size() == 2 && args[0] == "shell" &&
                       args[1] ==
                               "content read --uri content://com.voyemu.output.vehicle/navigation");
                assert(timeout > 0 && pending == 1024 * 1024 && separate && current(lease));
                polls = 0;

                return {*this};
            }
        } device;
        auto read = [&] {
            return NavigationFrameChannel::read(device, 1, 500, 2 * 1024 * 1024,
                                                {512, 512, 2048, 0, PixelLayout::rgba8888});
        };
        auto frame = read();
        assert(!frame.exit_code && frame.output == std::string(1024 * 1024, '\0') + device.end);
        device.end.assign(386, 'x');
        assert(read().exit_code);
        device.end.clear();
        device.diagnostic = "stderr";
        assert(read().exit_code);
        device.diagnostic.clear();
        device.exit.exit_code = 1;
        assert(read().exit_code);
        device.exit.exit_code = 0;
        device.replaced = true;
        assert(read().exit_code && device.generation == 2);
        assert(read().exit_code);
    }

    // Admission parsing: absent, unverified, evidence-free and incomplete
    // records never admit the path.
    {
        assert(!NavigationAdmission::load(tmp / "absent-admission.json"));
        const std::filesystem::path record = tmp / "admission.json";
        std::filesystem::remove(record);
        auto save = [&](const Json &value) {
            std::ofstream file(record, std::ios::binary | std::ios::trunc);
            file << value.dump();
        };
        save({{"schema", 1},
              {"verified", true},
              {"instance", "service"},
              {"u", "u-measured"},
              {"q", "q-measured"},
              {"binding", {{"key", Json::object()}}}});
        Json broken;
        {
            std::ifstream file(record, std::ios::binary);
            file >> broken;
        }
        assert(!NavigationAdmission::parse(broken));

        auto full = Fixture::make(NavigationView::small);
        const NavigationBinding &m = full.measured;
        const auto &k = m.key;
        const auto &s = k.surface;
        Json binding{{"key",
                      {{"session", k.session},
                       {"android_boot", k.android_boot},
                       {"qnx_boot", k.qnx_boot},
                       {"android_generation", k.android_generation},
                       {"qnx_generation", k.qnx_generation},
                       {"ivc", k.ivc},
                       {"show", k.show},
                       {"seq8", k.seq8},
                       {"view", k.view == NavigationView::small ? "small" : "full"},
                       {"subscriber_pid", k.subscriber_pid},
                       {"subscriber_uid", k.subscriber_uid},
                       {"subscriber_start", k.subscriber_start},
                       {"registration", k.registration},
                       {"screen_pid", k.screen_pid},
                       {"screen_incarnation", k.screen_incarnation},
                       {"screen_nonce", k.screen_nonce},
                       {"surface",
                        {{"activity", s.activity},
                         {"window", s.window},
                         {"layer", s.layer},
                         {"channel", s.channel},
                         {"owner_pid", s.owner_pid},
                         {"owner_uid", s.owner_uid},
                         {"logical_display", s.logical_display},
                         {"owner_start", s.owner_start}}}}},
                     {"geometry",
                      {{"width", m.geometry.width},
                       {"height", m.geometry.height},
                       {"stride_bytes", m.geometry.stride_bytes},
                       {"rotation_degrees", m.geometry.rotation_degrees},
                       {"format", "rgba8888"}}},
                     {"region",
                      {{"x", m.region.x},
                       {"y", m.region.y},
                       {"width", m.region.width},
                       {"height", m.region.height},
                       {"alpha", "straight"}}},
                     {"producer_clock", m.producer_clock},
                     {"producer_floor_ns", m.producer_floor_ns},
                     {"opened_ns", std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           m.opened.time_since_epoch())
                                           .count()},
                     {"max_age_ns", static_cast<std::uint64_t>(m.max_age.count())},
                     {"attachment",
                      {{"observation", m.attachment.observation}, {"event", m.attachment.event}}},
                     {"receipt", {{"publication", m.receipt.publication}, {"submitted", true}}},
                     {"nav", true},
                     {"ivicast", true},
                     {"verified_screen_alpha", true},
                     {"isolated_instrument_surface", true}};
        Json admitted{{"schema", 1},       {"verified", true},  {"instance", "service"},
                      {"u", "u-measured"}, {"q", "q-measured"}, {"binding", binding}};
        const auto parsed = NavigationAdmission::parse(admitted);

        assert(parsed && parsed->binding == m && parsed->instance == "service");
        // Every refused admission below must leave the whole path off: the
        // schema, the verification, the measurement evidence, the instance and
        // the identity fields of the binding itself.
        auto refused = [&](const char *field, const Json &value) {
            auto bad = admitted;
            bad[field] = value;
            assert(!NavigationAdmission::parse(bad));
        };
        refused("verified", Json(false));
        refused("q", Json(""));
        // The instance identity of the history itself is checked where the
        // source lives: a foreign instance must not produce a binding at all.
        assert(!navigation_binding(full.projection, "stale", full.measured));
        refused("schema", Json(2));
        {
            auto bad = admitted;
            bad["binding"]["key"]["session"] = "";
            assert(!NavigationAdmission::parse(bad));
        }
        auto bad = admitted;
        bad["binding"]["key"]["view"] = "near";
        assert(!NavigationAdmission::parse(bad));
        bad = admitted;
        bad["binding"]["region"]["alpha"] = "unknown";
        assert(!NavigationAdmission::parse(bad));
        bad = admitted;
        bad["binding"]["verified_screen_alpha"] = false;
        assert(!NavigationAdmission::parse(bad));

        // The identical record read back from its private session file.
        std::filesystem::remove(record);
        save(admitted);
        const auto loaded = NavigationAdmission::load(record);
        assert(loaded && loaded->binding == m && loaded->instance == "service");
        assert(!NavigationAdmission::load(tmp / "admission-absent.json"));
    }

    // The stock chain: Session producer over the transport, reader in _graphics.
    {
        auto full = Fixture::make(NavigationView::full);
        std::optional<NavigationTransmitter> transmitter;
        transmitter.emplace(backing, "service");
        FrameChannel channel;
        channel.pixels.assign(16, 'A');
        auto state = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            if (!channel.owner_present) {
                return {};
            }

            return std::pair{full.projection, full.measured};
        };

        // No frame yet: no publication, and the reader stays empty.
        {
            const auto direct = state();
            assert(direct);
            const auto bound = navigation_binding(direct->first, "service", direct->second);
            assert(bound);
        }
        assert(!transmitter->pull(channel, channel.lease, state, 500));
        std::optional<graphics::ScreenNavigationFeed> feed;
        feed.emplace(backing);
        auto probe = feed->poll();
        assert(!probe.revoked && !probe.show && !probe.frame);

        // First frame: the whole measured show reaches the reader intact.
        channel.frame_number = 1;
        assert(transmitter->pull(channel, channel.lease, state, 500));
        auto update = feed->poll();
        assert(update.show && !update.revoked && update.frame);
        assert(update.show->key == full.measured.key);
        assert(update.show->geometry == full.measured.geometry);
        assert(update.show->region.width == 2 && update.show->region.height == 2 &&
               update.show->region.alpha == ScreenStraight);
        assert(update.show->verified_screen_alpha && update.show->isolated_instrument_surface);
        // The installed source serves exactly the published pixels under the
        // transport producer clock, not a renewal or a foreign frame.
        const auto served = update.show->source->with_current(
                update.show->key, update.show->producer_now_ns, [](const auto &frame) {
                    assert(frame.number == 1);
                    assert(frame.pixels == media::Bytes(16, 'A'));

                    return true;
                });
        assert(served);
        // No new frame: nothing changes for the reader.
        channel.frame_number = 0;
        assert(!transmitter->pull(channel, channel.lease, state, 500));
        update = feed->poll();
        assert(!update.revoked && !update.show && !update.frame);

        // A new frame moves through the same show without rebinding it.
        channel.frame_number = 2;
        channel.producer_ns += 10;
        channel.producer_now += 10;
        channel.pixels.assign(16, 'B');
        assert(transmitter->pull(channel, channel.lease, state, 500));
        update = feed->poll();
        assert(update.frame && !update.show && !update.revoked);

        // A stale repeated frame retires the show for every reader instead of
        // renewing the previous pixels.
        channel.frame_number = 1;
        assert(!transmitter->pull(channel, channel.lease, state, 500));
        update = feed->poll();
        assert(update.revoked && !update.show);

        // The exchange restarts with a new show: a new observation, a new
        // surface event, publication and ivc generation, never the same
        // identity over a higher show number.
        auto next = Fixture::make(NavigationView::full, 4, 12, 77, 2, 8, 3);
        channel.frame_number = 3;
        channel.producer_ns += 200;
        channel.producer_now += 200;
        channel.pixels.assign(16, 'C');
        channel.publication = 12;
        channel.floor = 102;
        channel.ivc = 2;
        channel.show = 4;
        channel.observation = 8;
        channel.event = 3;
        auto next_state = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            return std::pair{next.projection, next.measured};
        };
        assert(transmitter->pull(channel, channel.lease, next_state, 500));
        update = feed->poll();
        assert(update.show && update.show->key.ivc == 2 && update.show->key.show == 4 &&
               update.frame);

        // Loss of the owner lease: the revoke reaches the reader, the
        // instruments own the screen again and no composed frame survives.
        channel.owner_present = false;
        assert(!transmitter->pull(channel, channel.lease, next_state, 500));
        update = feed->poll();
        assert(update.revoked && !update.show);

        // Cluster relaunch: the session replaces the backing of the show and never serves the
        // retired record. Windows cannot remove a backing that a live view still maps, so the
        // exchange restart closes its retired writer and reader before the replacement, and the
        // new feed opens the restarted backing by path, exactly as a relaunched worker does.
        feed.reset();
        transmitter.reset();
        std::error_code replaced;
        std::filesystem::remove(backing, replaced);
        assert(!replaced);
        NavigationTransmitter fresh(backing, "service");
        feed.emplace(backing);
        channel.owner_present = true;
        channel.frame_number = 4;
        channel.producer_ns += 200;
        channel.producer_now += 200;
        channel.pixels.assign(16, 'D');
        assert(fresh.pull(channel, channel.lease, next_state, 500));
        update = feed->poll();
        assert(update.show && update.frame);
        const auto resampled = update.show->source->with_current(
                update.show->key, update.show->producer_now_ns, [](const auto &frame) {
                    assert(frame.number == 4 && frame.pixels == media::Bytes(16, 'D'));

                    return true;
                });
        assert(resampled);
        unsigned probes = 0;
        auto relaunch = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            auto history = next.projection;

            if (++probes == 2) {
                history["cluster_generation"] = 3;
            }

            return std::pair{std::move(history), next.measured};
        };
        ++channel.frame_number;
        ++channel.producer_ns;
        ++channel.producer_now;
        assert(!fresh.pull(channel, channel.lease, relaunch, 500) && probes == 2);
        update = feed->poll();
        assert(update.revoked && !update.show && !update.frame);
    }

    // Owner substitution, both modes and the closed default path.
    {
        auto small = Fixture::make(NavigationView::small);
        auto foreign = Fixture::make(NavigationView::small, 3, 11, 99);
        const auto second = tmp / "navigation-ipc-second.bin";
        std::error_code second_stale;
        std::filesystem::remove(second, second_stale);
        NavigationTransmitter transmitter(second, "service");
        FrameChannel channel;
        channel.view = 1;
        channel.producer_ns = 206;
        channel.producer_now = 207;
        channel.pixels.assign(16, 'E');
        auto present = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            return std::pair{small.projection, small.measured};
        };
        auto substituted = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            return std::pair{small.projection, foreign.measured};
        };
        channel.frame_number = 5;
        assert(transmitter.pull(channel, channel.lease, present, 500));
        graphics::ScreenNavigationFeed feed(second);
        auto update = feed.poll();
        assert(update.show && update.show->key.view == NavigationView::small);

        // The substituted owner does not match the observed journal: the show
        // retires for every reader without publishing the foreign identity.
        assert(!transmitter.pull(channel, channel.lease, substituted, 500));
        update = feed.poll();
        assert(update.revoked && !update.show);

        // The full mode of the same exchange travels through the transport:
        // a new observation and surface event carry the new show.
        auto full = Fixture::make(NavigationView::full, 5, 12, 77, 1, 8, 3);
        channel.frame_number = 6;
        channel.producer_ns += 300;
        channel.producer_now += 300;
        channel.pixels.assign(16, 'F');
        channel.view = 4;
        channel.show = 5;
        channel.observation = 8;
        channel.event = 3;
        channel.publication = 12;
        channel.floor = 102;
        auto full_state = [&]() -> std::optional<std::pair<Json, NavigationBinding>> {
            return std::pair{full.projection, full.measured};
        };
        assert(transmitter.pull(channel, channel.lease, full_state, 500));
        update = feed.poll();
        assert(update.show && update.show->key.view == NavigationView::full && update.frame);

        // The default graphics worker with no admitted show opens nothing: no
        // backing, no reader state, no revoked or published show at all.
        graphics::ScreenNavigationFeed idle(tmp / "navigation-ipc-idle.bin");
        auto none = idle.poll();
        assert(!none.revoked && !none.show && !none.frame);
        assert(!idle.poll().frame);
    }

    // Every consumer of this run is out of scope here; the final cleanup is best effort and
    // never terminates a run that passed all of its assertions.
    std::error_code cleanup;
    std::filesystem::remove(backing, cleanup);
    std::filesystem::remove(tmp / "navigation-ipc-second.bin", cleanup);
    std::filesystem::remove(tmp / "admission.json", cleanup);

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

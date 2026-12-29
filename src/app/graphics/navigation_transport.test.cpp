#include "navigation_transport.hpp"
#include "os/fs.hpp"
#include <cassert>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <system_error>
#include <vector>
using namespace voyemu;
using namespace std::chrono_literals;

namespace {
template <class Function> void rejects(Function f) {
    bool thrown = false;

    try {
        f();
    } catch (const std::exception &) {
        thrown = true;
    }

    assert(thrown);
}

media::NavigationBinding binding() {
    media::NavigationBinding b;

    b.key.session = "session-1";
    b.key.android_boot = "android-boot";
    b.key.qnx_boot = "qnx-boot";
    b.key.android_generation = 5;
    b.key.qnx_generation = 6;
    b.key.ivc = 7;
    b.key.show = 8;
    b.key.seq8 = 43;
    b.key.view = media::NavigationView::small;
    b.key.subscriber_pid = 44;
    b.key.subscriber_uid = 10001;
    b.key.subscriber_start = 12;
    b.key.registration = 4;
    constexpr std::string_view activity =
            "com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity";
    b.key.surface = {std::string(activity),
                     std::string("a u0 ") + std::string(activity) + "}:",
                     std::string(activity) + "#0",
                     "Cluster-Navi-Display/ImageReader",
                     77,
                     10004,
                     9,
                     123};
    b.key.screen_pid = 71;
    b.key.screen_incarnation = 72;
    b.key.screen_nonce = "nonce";
    b.geometry = {2, 2, 8, 0, media::PixelLayout::rgba8888};
    b.producer_clock = "android.nanoTime";
    b.producer_floor_ns = 101;
    b.opened = media::ReadClock::now() - 1ms;
    b.max_age = 1s;
    b.attachment = {b.key, 7, 2};
    b.receipt = {b.key, 7, 11, 2, true};
    b.nav = true;
    b.ivicast = true;
    b.verified_screen_alpha = true;
    b.isolated_instrument_surface = true;
    b.region = {1, 2, 2, 2, media::ScreenAlpha::straight};

    return b;
}

media::NavigationFrame frame(std::uint64_t number, std::uint64_t producer_ns) {
    media::NavigationFrame f;

    f.key = binding().key;
    f.geometry = {2, 2, 8, 0, media::PixelLayout::rgba8888};
    f.number = number;
    f.producer_ns = producer_ns;
    f.producer_clock = "android.nanoTime";
    f.read = media::ReadClock::now();
    f.pixels = media::Bytes(16, 0xAB);

    return f;
}

std::filesystem::path place(const char *root) {
    std::random_device random;
    const auto name = "navigation-transport-" + std::to_string(random()) + "-" +
                      std::to_string(random());
    auto directory = std::filesystem::path(root) / name;

    std::filesystem::create_directories(directory);

    return directory / "navigation.transport";
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) {
            std::cerr << "usage: navigation_transport_test TMP_DIRECTORY\n";

            return 2;
        }

        const auto path = place(argv[1]);

        // A binding and its frame survive the round trip with byte-identical pixels.
        auto first = binding();
        {
            navi::Writer writer(path);
            rejects([&] {
                navi::Writer second(path);
            });
            navi::Reader reader(path);
            auto update = reader.latest();
            assert(!update && !reader.display().show);
            const navi::DisplayLease lease{1, 2, 3, 4, 5, 6};
            rejects([&] {
                writer.display(lease);
            });
            rejects([&] {
                navi::Reader shared(path, true);
            });
            assert(!reader.display().show && !reader.latest());
            const auto initial = frame(1, 102);
            writer.publish(first, initial, 105);
            update = reader.latest();
            assert(update && update->binding && update->frame && update->producer_now == 105 &&
                   !update->revoked);
            const auto &received = *update->binding;
            assert(received == first);
            assert(received.attachment.key == received.receipt.key);
            assert(update->frame->pixels == initial.pixels);
            assert(update->frame->number == 1 && update->frame->producer_ns == 102);
            assert(reader.producer_sample() == 105);

            // The same binding republished with a newer frame carries no identity change.
            const auto next = frame(2, 106);
            writer.publish(first, next, 108);
            update = reader.latest();
            assert(update && !update->binding && update->frame &&
                   update->frame->pixels == next.pixels &&
                   update->binding.value_or(first) == first);
            assert(reader.producer_sample() == 108);

            // A changed binding is reported exactly once, even without a frame.
            auto replacement = first;
            replacement.key.show = 9;
            replacement.key.seq8 = 44;
            replacement.attachment = {replacement.key, 13, 4};
            replacement.receipt = {replacement.key, 13, 15, 4, true};
            writer.publish(replacement, {}, 110);
            update = reader.latest();
            assert(update && update->binding && !update->frame && update->producer_now == 110);
            assert(*update->binding == replacement);

            // Revocation retires the show for every reader.
            writer.revoke();
            update = reader.latest();
            assert(update && update->revoked && !update->binding && !update->frame);

            // A later publish starts a fresh identity from the same writer.
            writer.publish(replacement, frame(3, 120), 121);
            update = reader.latest();
            assert(update && update->binding && update->frame && update->frame->number == 3);

            // Rejected extents never reach the backing.
            rejects([&] {
                auto oversized = frame(4, 130);
                oversized.pixels.assign(navi::pixel_capacity + 1, 1);
                writer.publish(first, oversized, 131);
            });
            rejects([&] {
                writer.publish(first, {}, 0);
            });
            assert(!reader.latest());
        }

        // A reader with a retired writer drains every published record and then stays silent.
        // Windows cannot remove a backing that a live view still maps, and no cleanup may
        // throw out of the test: the retired reader closes before its file goes away, the
        // replacement reopens by path like the production exchange restart does, and the
        // cleanup uses the non-throwing overloads only.
        {
            navi::Reader reader(path);
            const auto tail = reader.latest();
            assert(tail && tail->frame && tail->frame->number == 3 && !tail->revoked);
            assert(!reader.latest());
        }
        {
            std::error_code retired;
            std::filesystem::remove(path, retired);
            assert(!retired);
            navi::Writer writer(path);
            auto renewed = binding();
            renewed.key.show = 30;
            renewed.attachment = {renewed.key, 17, 6};
            renewed.receipt = {renewed.key, 17, 18, 6, true};
            writer.publish(renewed, frame(5, 140), 141);

            navi::Reader reader(path);
            const auto update = reader.latest();
            assert(update && update->binding && update->frame && update->frame->number == 5 &&
                   *update->binding == renewed);
        }

        // A shared display is not a legacy navigation channel. The producer
        // supplies two independent, pinned client commits, not one GL window.
        {
            using namespace graphics;
            auto backing = path.parent_path() / "display";
            navi::Writer writer(backing, true);
            navi::Reader reader(backing, true);
            rejects([&] {
                navi::Reader legacy(backing);
            });
            constexpr std::size_t pitch = frames::stride + 16;
            auto u = std::make_shared<std::vector<std::byte>>(pitch * frames::height,
                                                              std::byte{255});
            auto q = std::make_shared<std::vector<std::byte>>(2 * frames::pixel_bytes);
            (*u)[pitch] = std::byte{42};
            (*q)[frames::pixel_bytes] = std::byte{62};
            const auto t = DisplayClock::now();
            const auto ns =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch())
                            .count();
            const navi::DisplayLease lease{
                    1, 2, 3, 4, std::uint64_t(ns), std::uint64_t(ns + 245000000)};
            writer.display(lease);
            assert(reader.display() == lease && !reader.latest());
            assert(writer.import_display(lease, 5, {}) == navi::Import::missing);
            navi::DisplayUpdate out;
            assert(!reader.read_display(lease, out));
            navi::DisplayInputs inputs;
            DisplayPlane la{la_output, {2, 3, 10},        1,
                            11,        frames::width,     frames::height,
                            pitch,     PlaneFormat::rgba, PlaneAlpha::opaque,
                            t,         t + 240ms,         *u};
            DisplayPlane base{cluster_base,
                              {5, 6, 7},
                              2,
                              21,
                              frames::width,
                              frames::height,
                              frames::stride,
                              PlaneFormat::bgra,
                              PlaneAlpha::straight,
                              t,
                              t + 240ms,
                              std::span(*q).first(frames::pixel_bytes)};
            auto overlay = base;
            overlay.route = cluster_overlay;
            overlay.buffer = 3;
            overlay.pixels = std::span(*q).subspan(frames::pixel_bytes);
            inputs.android = [&](auto) {
                return navi::Scanout{u, {la}, [] {
                                         return true;
                                     }};
            };
            inputs.cluster = [&](auto) {
                return navi::Scanout{q, {overlay, base}, [] {
                                         return true;
                                     }};
            };
            auto send = [&] {
                return writer.import_display(lease, 5, inputs);
            };
            // STOP while the A11 consumer waits for acquire must not start a WFD acquire.
            auto android = inputs.android;
            auto cluster = inputs.cluster;
            unsigned second_acquires = 0;
            inputs.cluster = [&](auto token) {
                ++second_acquires;

                return cluster(token);
            };
            inputs.android = [&](auto token) {
                writer.revoke();

                return android(token);
            };
            assert(send() == navi::Import::lost && !second_acquires && u.use_count() == 1);
            inputs.android = android;
            writer.display(lease);
            la.route.port = 4;
            assert(send() == navi::Import::lost && !second_acquires);
            la.route = la_output;
            inputs.cluster = cluster;
            la.sampled = t - 1ms;
            assert(send() == navi::Import::waiting && !reader.read_display(lease, out));
            la.sampled = t;
            base.sampled = t - 1ms;
            assert(send() == navi::Import::waiting && !reader.read_display(lease, out));
            assert(u.use_count() == 1 && q.use_count() == 1);
            base.sampled = t;
            assert(send() == navi::Import::committed && reader.read_display(lease, out));
            assert(out.count == 3 && out.planes[0].pixels[frames::stride] == std::byte{42} &&
                   out.planes[2].pixels[0] == std::byte{62});
            assert(send() == navi::Import::unchanged && !reader.read_display(lease, out));
            ++la.commit;
            la.sampled = t - 1ms;
            assert(send() == navi::Import::lost);
            la.sampled = t;

            // A fence lost during the copy must leave the published slot alone,
            // including after two consecutive failures on a two-slot backing.
            for (unsigned attempt = 0; attempt != 2; ++attempt) {
                int checks = 0;
                inputs.cluster = [&](auto token) {
                    auto result = cluster(token);

                    result.current = [&] {
                        return ++checks == 1;
                    };

                    return result;
                };
                assert(send() == navi::Import::lost && checks == 2 && reader.current(out.revision));
            }

            inputs.cluster = cluster;
            ++overlay.commit;
            assert(send() == navi::Import::lost);
            ++base.commit;
            la.route.port = 4;
            assert(send() == navi::Import::lost);
            la.route = la_output;
            ++la.owner.incarnation;
            assert(send() == navi::Import::lost);
            --la.owner.incarnation;
            assert(send() == navi::Import::committed && !reader.current(out.revision));
            writer.revoke();
            assert(!reader.display().show && !reader.read_display(lease, out) &&
                   u.use_count() == 1 && q.use_count() == 1);
        }

        // A reader of an absent backing stays silent.
        {
            navi::Reader reader(std::filesystem::path(argv[1]) / "navigation-transport-absent.bin");
            assert(!reader.latest());
            assert(reader.producer_sample() == 0);
        }

        // The per-run directory of this test is its own private output: removal of the whole
        // tree is best effort and never fails the run that already passed.
        std::error_code cleanup;
        std::filesystem::remove_all(path.parent_path(), cleanup);

        return 0;
    } catch (const std::exception &) {
        return 1;
    }
}

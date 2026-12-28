#include "media_rpc.hpp"
#include "media_rpc_test_host.hpp"
#include "model.hpp"
#include "os/fs.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include <cassert>
#include <exception>
#include <fstream>
#include <iostream>
using namespace voyemu;

template <class Function> void rejects(Function f) {
    bool rejected = false;

    try {
        f();
    } catch (const std::exception &) {
        rejected = true;
    }

    assert(rejected);
}

static void navigation() {
    using namespace media;
    using namespace std::chrono_literals;
    const Bytes inventory{10, 4, 8, 4, 16, 2, 10, 6, 8, 8, 16, 3, 40, 7};
    assert((decode_displays(inventory) == std::vector<GuestDisplay>{{0, 4, 2}, {7, 8, 3}}));

    for (std::size_t n = 1; n < inventory.size(); ++n) {
        const auto prefix = std::span(inventory).first(n);

        if (n == 6) {
            // This is a complete one-display inventory, not a broken entry.
            assert((decode_displays(prefix) == std::vector<GuestDisplay>{{0, 4, 2}}));
        } else {
            rejects([&] {
                decode_displays(prefix);
            });
        }
    }

    rejects([] {
        decode_displays(Bytes{10, 4, 8, 4, 16, 2, 10, 4, 8, 4, 16, 2});
    });
    rejects([] {
        decode_displays(Bytes{10, 6, 8, 4, 16, 2});
    });
    rejects([] {
        decode_displays(Bytes{10, 4, 8, 4, 8, 2});
    });
    const std::string windows =
            "Window #3 Window{aa u0 " + std::string(instrument_activity) +
            "}:\n mDisplayId=7 rootTaskId=4 mSession=Session{bb 17:u0a18}\n mOwnerUid=18\n"
            " mHasSurface=true isReadyForDisplay()=true mWindowRemovalAllowed=false\n"
            " mSurface=Surface(name=" +
            std::string(instrument_activity) +
            ")/@0xabc\n mDrawState=HAS_DRAWN mLastHidden=false\n";
    const std::string layer = std::string(instrument_activity) + "#0\n";
    assert(!navigation_candidate(windows + windows, layer));
    assert(!navigation_candidate(windows, layer + layer));
    assert(!navigation_candidate(windows, "com.baidu.naviauto/NaviAutoActivity#0\n"));
    assert(!navigation_candidate(windows.substr(0, windows.find("mHasSurface")), layer));
    auto candidate_window = navigation_candidate(windows, layer);
    assert(candidate_window && candidate_window->owner_pid == 17 &&
           candidate_window->owner_uid == 18 && candidate_window->logical_display == 7 &&
           !candidate_window->identified());
    auto surface = *candidate_window;
    surface.owner_start = 99;
    surface.channel = "private";
    const GuestDisplay screens[]{{0, 4, 2}, {3, 4, 2}, {6, 4, 2}};
    NavigationProbe probe{surface, {6, 4, 2}, screens};
    assert(!probe.isolated());
    auto refused = [&](int timeout, const char *code) {
        try {
            probe_navigation({}, probe, timeout);
            assert(false);
        } catch (const VoyemuError &error) {
            assert(error.code() == code);
        }
    };
    refused(100, "MEDIA_DISPLAY");
    probe.sdk.id = 8;
    assert(probe.isolated());
    refused(0, "MEDIA_TIMEOUT");
    probe.surface.activity = "com.baidu.naviauto/com.baidu.naviauto.NaviAutoActivity";
    assert(!probe.isolated());

    const auto now = ReadClock::now();
    NavigationKey key{"session", "android", "qnx", 1, 2,       3, 4,  255,    NavigationView::full,
                      5,         6,         7,     8, surface, 9, 10, "nonce"};
    NavigationGeometry geometry{4, 2, 20, 90, PixelLayout::rgba8888};
    NavigationBinding binding{key,        geometry,    {0, 0, 2, 4, ScreenAlpha::premultiplied},
                              "producer", 100,         now,
                              10ms,       {key, 1, 1}, {key, 1, 10, 1, true},
                              true,       true,        true,
                              true};
    NavigationFrame frame{key, geometry, 1, 101, "producer", now, Bytes(40, 1)};
    struct Transport {
        struct Reply {
            int exit_code{};
            bool timed_out{};
            std::string output;
        } reply;
        bool live = true;

        bool current(int lease) const {
            return live && lease == 8;
        }

        Reply read_frame(int, std::size_t limit, int) {
            assert(limit == maximum_message);

            return reply;
        }
    } channel;
    auto proof = binding;
    proof.key.surface.channel = "Cluster-Navi-Display/ImageReader";
    proof.attachment.key = proof.receipt.key = proof.key;
    proof.geometry = {4, 2, 16, 0, PixelLayout::rgba8888};
    proof.region = {0, 0, 4, 2, ScreenAlpha::straight};
    proof.producer_clock = "android.nanoTime";
    proof.max_age = 1s;
    auto snapshot = [&] {
        return std::optional{proof};
    };
    const std::string pixels(32, '\x82');
    const auto packet = "3 4 255 4 5 6 8 1 1 10 7 4 2 100 2 101 102\n" + pixels;
    auto attempt = [&](std::string data, bool expected) {
        NavigationSource sink;
        NavigationPull pull(sink);
        channel.reply.output = data;
        assert(pull.update(channel, 8, snapshot, 100) == expected);
        auto latest = sink.latest(proof.key, 103, ReadClock::now());
        assert(latest.has_value() == expected);

        if (expected) {
            assert(latest->pixels == Bytes(32, 130) && latest->producer_ns == 101);
            channel.reply.output.clear();
            assert(!pull.update(channel, 8, snapshot, 100));
            // Empty means hold, not a publication. Replaying the frame retires the show.
            assert(sink.latest(proof.key, 103, ReadClock::now()));
            channel.reply.output = packet;
            assert(!pull.update(channel, 8, snapshot, 100));
            assert(!sink.latest(proof.key, 103, ReadClock::now()));
        }

        assert(!sink.bound() && !pull.active() && !sink.receiver_sample());
    };
    attempt(packet, true);

    for (std::size_t n = 1; n < packet.size(); ++n) {
        attempt(packet.substr(0, n), false);
    }

    attempt(packet + "\n", false);
    attempt("4" + packet.substr(1), false);
    attempt("3 3" + packet.substr(3), false);
    attempt("3 4 255 4 5 6 8 1 1 10 7 4 2 100 2 101 2000000000\n" + pixels, false);
    channel.live = false;
    attempt(packet, false);
    channel.live = true;
    proof.ivicast = false;
    attempt(packet, false);
    proof.ivicast = true;
    NavigationSource regressed;
    assert(regressed.bind(proof));
    NavigationFrame fresh{proof.key, proof.geometry, 1, 101, proof.producer_clock, now, Bytes(32)};
    assert(regressed.offer(fresh, 102, now));
    assert(regressed.latest(proof.key, 500000101, now));
    assert(!regressed.latest(proof.key, 50000101, now));
    assert(!regressed.latest(proof.key, 500000101, now));
    assert(!regressed.bind(proof));
    NavigationSource changed;
    NavigationPull upload(changed);
    int reads = 0;
    const auto updated = upload.update(
            channel, 8,
            [&] {
                auto current = snapshot();

                if (++reads == 2) {
                    current->key.show++;
                }

                return current;
            },
            100);
    assert(!updated);
    assert(reads == 2 && !changed.bound() && !upload.active());
    assert(!changed.latest(proof.key, 103, ReadClock::now()));
    NavigationSource source;

    assert(!source.offer(frame, 105, now));
    auto unproven = binding;
    unproven.attachment = {};
    assert(!source.bind(unproven));
    unproven = binding;
    unproven.receipt.submitted = false;
    assert(!source.bind(unproven));

    for (auto missing : {&NavigationBinding::nav, &NavigationBinding::ivicast}) {
        auto candidate = binding;
        candidate.*missing = false;
        assert(!source.bind(candidate));
    }

    unproven = binding;
    unproven.receipt.surface_event = 0;
    assert(!source.bind(unproven));
    assert(source.bind(binding));
    assert(!source.offer(frame, 100, now));
    assert(!source.offer(frame, 20000000, now));
    assert(source.offer(frame, 105, now));
    assert(!source.offer(frame, 106, now));
    auto foreign = [&](auto change) {
        auto next = frame;
        next.number++;
        next.producer_ns++;
        change(next.key);
        assert(!source.offer(next, 107, now));
        assert(!source.latest(next.key, 107, now));
    };
    foreign([](auto &k) {
        k.android_generation++;
    });
    foreign([](auto &k) {
        k.qnx_generation++;
    });
    foreign([](auto &k) {
        k.show++;
    });
    foreign([](auto &k) {
        k.ivc++;
    });
    foreign([](auto &k) {
        k.registration++;
    });
    foreign([](auto &k) {
        k.surface.channel = "other";
    });
    foreign([](auto &k) {
        k.surface.owner_start++;
    });
    foreign([](auto &k) {
        k.screen_nonce = "other";
    });
    foreign([](auto &k) {
        k.screen_incarnation++;
    });
    assert(source.latest(key, 108, now).value().number == 1);
    frame.number++;
    assert(!source.offer(frame, 109, now));
    frame.producer_ns++;
    assert(source.offer(frame, 110, now)); // Same pixels, new producer buffer.
    assert(source.latest(key, 111, now).value().number == 2);
    assert(!source.latest(key, 112, now + 11ms));
    assert(!source.latest(key, 112, now));
    assert(!source.bind(binding)); // Expiry retires A.
    const auto first = binding;
    const auto first_frame = frame;
    auto reopen = [&] {
        ++key.show;
        ++key.seq8;
        binding.key = frame.key = key;
        binding.attachment = {key, key.show, key.show};
        binding.receipt = {key, key.show, 10 + key.show, key.show, true};
        binding.producer_floor_ns = frame.producer_ns++;
        ++frame.number;
    };
    reopen(); // Same PID, view, registration and Surface; only the show changed.
    auto late = binding;
    late.attachment = first.attachment;
    assert(!source.bind(late));
    late = binding;
    late.receipt.observation = first.receipt.observation;
    assert(!source.bind(late));
    // Matching records from a retired observation are still stale.
    late.attachment.observation = late.receipt.observation;
    assert(!source.bind(late));
    late = binding;
    late.receipt.publication = first.receipt.publication;
    assert(!source.bind(late));
    late = binding;
    late.receipt.surface_event = 0;
    assert(!source.bind(late));
    assert(!source.offer(frame, 110, now));
    assert(!source.latest(key, 110, now));
    assert(source.bind(binding));
    assert(!source.offer(first_frame, 110, now));
    assert(source.offer(frame, 110, now));
    auto partial = frame;
    partial.pixels.pop_back();
    assert(!source.offer(partial, 110, now));
    assert(!source.latest(key, 110, now));
    reopen();
    assert(source.bind(binding));
    frame.geometry.rotation_degrees = 180;
    assert(!source.offer(frame, 110, now));
    key.view = NavigationView::small;
    reopen();
    binding.geometry.stride_bytes = UINT32_MAX;
    assert(!source.bind(binding));
    binding.geometry = frame.geometry;
    // The measured region follows the rotated geometry the provider supplied.
    const bool swap = binding.geometry.rotation_degrees == 90 ||
                      binding.geometry.rotation_degrees == 270;
    binding.region = {0, 0, swap ? binding.geometry.height : binding.geometry.width,
                      swap ? binding.geometry.width : binding.geometry.height,
                      binding.region.alpha};
    assert(source.bind(binding));
    assert(source.offer(frame, 111, now));
    source.clear();
    assert(!source.latest(frame.key, 111, now));
    assert(!source.offer(frame, 111, now));
    assert(!source.bind(binding));
    ++key.ivc;
    reopen();
    assert(source.bind(binding));
    assert(source.offer(frame, 111, now));
    assert(source.latest(key, 111, now));
}

int main(int argc, char **argv) try {
    if (argc == 4 && std::string_view(argv[1]) == "--rpc-failure") {
        const auto port = static_cast<unsigned>(std::stoul(argv[2]));
        const std::string secret = "MEDIA_RPC_PRIVATE_SENTINEL_7941";
        std::string observed;
        try {
            media::capture_image({port, secret, {}}, {0, 1920, 720}, 1500);
        } catch (const std::exception &error) {
            observed = error.what();
        }

        const std::string expected =
                "MEDIA_RPC_UNKNOWN: local SDK request did not complete method=getScreenshot " +
                std::string(argv[3]);

        if (observed != expected) {
            std::cerr << "observed: " << observed << '\n';
        }

        assert(observed == expected);

        for (const auto forbidden :
             {secret, std::string("127.0.0.1"), std::string("authorization"),
              std::string("grpc-message"), std::string("/android.emulation.control")}) {
            assert(observed.find(forbidden) == std::string::npos);
        }

        std::cout << observed << '\n';

        return 0;
    }

    navigation();
    const auto project = std::filesystem::absolute(__FILE__)
                                 .parent_path()
                                 .parent_path()
                                 .parent_path()
                                 .parent_path();
    const auto base = argc == 2 ? std::filesystem::path(argv[1]) : project / ".local/build/tmp";
    const std::string id = "0123456789abcdef0123456789abcdef";
    // The rear screen region has its own extent.
    const auto pixel_bytes = media::GuestDisplay{2, 1902, 540}.pixel_bytes();
    const auto root = base / ("voyemu-media-rpc-" + random_token());
    ensure_private_directory(root);
    const auto descriptor = root / "pid_123.ini", record = root / "connection.json";
    auto ini = [&](const std::string &extra = "") {
        // The SDK descriptor of a Windows engine must be owned by the current user.
        if (voyemu::os::host_windows && !std::filesystem::exists(descriptor)) {
            assert(voyemu::os::create_private_file(descriptor));
        }

        std::ofstream file(descriptor);
        file << "port.serial=5566\ngrpc.port=45992\ngrpc.token=" << std::string(32, '1') << "\n"
             << extra;
    };
    ini();
    write_private_json(record, {{"schema", 1},
                                {"session_id", id},
                                {"vm_pid", 123},
                                {"grpc_port", 45992},
                                {"serial_port", 5566},
                                {"discovery", descriptor.string()}});
    auto connection = media::read_connection(record, id);
    assert(connection.port == 45992 && connection.bearer == std::string(32, '1'));
    rejects([&] {
        media::read_connection(record, "another-session");
    });
    ini("grpc.port=1234\n");
    rejects([&] {
        media::read_connection(record, id);
    });
    ini();
    { std::ofstream empty(descriptor); }
    rejects([&] {
        media::read_connection(record, id);
    });
    ini(std::string(32769, 'x'));
    rejects([&] {
        media::read_connection(record, id);
    });
    ini();
    std::filesystem::rename(descriptor, root / "saved.ini");
    std::error_code symlink_error;
    std::filesystem::create_symlink(root / "saved.ini", descriptor, symlink_error);

    if (symlink_error) {
        std::cout << "SKIP descriptor reparse fixture: " << symlink_error.message() << '\n';
    } else {
        rejects([&] {
            media::read_connection(record, id);
        });
        std::filesystem::remove(descriptor);
    }

    std::filesystem::rename(root / "saved.ini", descriptor);
    std::error_code hardlink_error;
    std::filesystem::create_hard_link(descriptor, root / "alias.ini", hardlink_error);

    if (hardlink_error) {
        std::cout << "SKIP descriptor hardlink fixture: " << hardlink_error.message() << '\n';
    } else {
        rejects([&] {
            media::read_connection(record, id);
        });
        std::filesystem::remove(root / "alias.ini");
    }

    // The foreign owner case assigns Everyone as the owner of a Windows file.
    if (voyemu::os::host_windows) {
        const bool foreign = assign_world_owner(descriptor);

        if (foreign) {
            rejects([&] {
                media::read_connection(record, id);
            });
            std::filesystem::remove(descriptor);
            ini();
        } else {
            std::cout
                    << "SKIP descriptor foreign owner: assignment not confirmed by SID readback\n";
        }
    }

    rejects([&] {
        media::send_input(connection, "arbitrary-method", {});
    });
    rejects([&] {
        media::capture_image(connection, {11, 1920, 720});
    });
    rejects([&] {
        media::capture_image(connection, {0, 3840, 2160});
    });
    rejects([&] {
        media::capture_image(connection, {0, 1920, 720}, 0);
    });
    rejects([&] {
        media::MappedFrame frame(root / "buffers", 0);
    });
    rejects([&] {
        media::MappedFrame frame(root / "buffers", media::maximum_pixel_bytes + 1);
    });
    assert(connection.frame_directory == root / "media-frames");
    assert(!std::filesystem::exists(connection.frame_directory));

    // Windows pins the mapped frame file against deletion and truncation and may refuse links.
    if (voyemu::os::host_windows) {
        std::filesystem::path frame_path;
        {
            media::MappedFrame frame(root / "buffers", pixel_bytes);
            const auto handle = frame.handle();
            assert(handle.starts_with("file:///"));
            frame_path = handle.substr(std::string("file:///").size());
            assert(private_frame_file(frame_path, pixel_bytes));
            {
                std::fstream file(frame_path, std::ios::in | std::ios::out | std::ios::binary);
                file.put(33);
            }
            assert(frame.pixels().front() == 33);
        }
        assert(!std::filesystem::exists(frame_path));
        rejects([&] {
            media::MappedFrame frame("relative-directory", pixel_bytes);
        });
        std::error_code frame_symlink_error;
        std::filesystem::create_symlink(root / "buffers", root / "linked-buffers",
                                        frame_symlink_error);

        if (frame_symlink_error) {
            std::cout << "SKIP frame reparse fixture: " << frame_symlink_error.message() << '\n';
        } else {
            rejects([&] {
                media::MappedFrame frame(root / "linked-buffers", pixel_bytes);
            });
            std::filesystem::remove(root / "linked-buffers");
        }

        // Windows pins a mapped file against deletion and truncation, so the hard link and the
        // extent change are attempted while the region is live and cleaned up after release.
        bool frame_alias = false;
        {
            media::MappedFrame frame(root / "buffers", pixel_bytes);
            frame_path = frame.handle().substr(std::string("file:///").size());
            std::error_code frame_hardlink_error;
            std::filesystem::create_hard_link(frame_path, root / "frame-alias",
                                              frame_hardlink_error);

            if (frame_hardlink_error) {
                std::cout << "SKIP frame hardlink fixture: " << frame_hardlink_error.message()
                          << '\n';
            } else {
                frame_alias = true;
                rejects([&] {
                    frame.pixels();
                });
            }

            std::error_code frame_resize_error;
            std::filesystem::resize_file(frame_path, 8, frame_resize_error);

            if (frame_resize_error) {
                std::cout << "frame extent refused by pinned mapping: "
                          << frame_resize_error.message() << '\n';
            } else {
                rejects([&] {
                    frame.pixels();
                });
            }
        }

        if (frame_alias) {
            assert(std::filesystem::exists(frame_path));
            std::filesystem::remove(root / "frame-alias");
            std::filesystem::remove(frame_path);
        }

        std::atomic<bool> stopped{true};
        media::ScreenshotStream raw(connection, {0, 1920, 720}, true);
        raw.run(stopped, [](media::Image) {
            assert(false);
        });
        assert(!std::filesystem::exists(connection.frame_directory));
    } else {
        std::filesystem::path frame_path;
        {
            media::MappedFrame frame(root / "buffers", pixel_bytes);
            frame_path = frame.handle().substr(7);
            assert(private_frame_file(frame_path, pixel_bytes));
            {
                std::fstream file(frame_path, std::ios::in | std::ios::out | std::ios::binary);
                file.put(33);
            }
            assert(frame.pixels().front() == 33);
            std::filesystem::create_hard_link(frame_path, root / "frame-alias");
            rejects([&] {
                frame.pixels();
            });
            std::filesystem::remove(root / "frame-alias");
            std::filesystem::resize_file(frame_path, 8);
            rejects([&] {
                frame.pixels();
            });
            std::filesystem::resize_file(frame_path, pixel_bytes);
        }
        assert(!std::filesystem::exists(frame_path));
        rejects([&] {
            media::MappedFrame frame("relative-directory", pixel_bytes);
        });
        std::filesystem::create_symlink(root / "buffers", root / "linked-buffers");
        rejects([&] {
            media::MappedFrame frame(root / "linked-buffers", pixel_bytes);
        });
        std::filesystem::remove(root / "linked-buffers");
    }

    std::filesystem::remove_all(root);
    std::cout << "owned SDK discovery, stale epoch and closed-method guards passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

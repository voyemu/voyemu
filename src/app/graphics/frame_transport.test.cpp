#include "frame_transport.hpp"
#include "screen_mask.hpp"
#include <cassert>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace voyemu::frames;
namespace {
template <class F> void rejects(F f) {
    bool thrown = false;

    try {
        f();
    } catch (const std::exception &) {
        thrown = true;
    }

    assert(thrown);
}

template <class T> void put(std::vector<std::byte> &bytes, std::size_t at, T value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

std::vector<std::byte> bmp(unsigned bits, bool top_down) {
    auto row = std::size_t(width) * (bits / 8);
    std::vector<std::byte> b(54 + row * height);

    b[0] = std::byte{'B'};
    b[1] = std::byte{'M'};
    put(b, 10, std::uint32_t(54));
    put(b, 14, std::uint32_t(40));
    put(b, 18, std::int32_t(width));
    put(b, 22, top_down ? -std::int32_t(height) : std::int32_t(height));
    put(b, 26, std::uint16_t(1));
    put(b, 28, std::uint16_t(bits));

    for (std::size_t y = 0; y < height; y++) {
        for (std::size_t x = 0; x < width; x++) {
            auto at = 54 + (top_down ? y : height - 1 - y) * row + x * (bits / 8);
            b[at] = std::byte(y % 251);
            b[at + 1] = std::byte(x % 251);
            b[at + 2] = std::byte{53};

            if (bits == 32) {
                b[at + 3] = std::byte{0};
            }
        }
    }

    return b;
}

using usize = std::size_t;
#define QGFX_QINGGAN11_MCU 1
#include "../../guest/qnx/screen_pixels.c"
#undef QGFX_QINGGAN11_MCU
#include "../../guest/qnx/screen_underlay.h"

void underlay_control() {
    std::vector<unsigned char> top(pixel_bytes), scratch(pixel_bytes), bottom(pixel_bytes, 255);
    // A frozen upper control and an opaque asymmetric counter below it. No OEM data.
    const auto offset = stride * 23 + 4 * 31;

    top[offset + 7] = 128;
    top[offset + 4] = 100;
    top[offset + 11] = 255;
    const auto clean = top;
    unsigned char grid[] = {1, 0, 10, 255, 2, 0, 20, 255, 3, 0, 30, 255, 0, 0, 0, 0,
                            4, 0, 40, 255, 5, 0, 50, 255, 6, 0, 60, 255, 0, 0, 0, 0};
    ScreenRegion region{31, 23, 3, 2, ScreenStraight};
    ScreenSource source{grid, 3, 2, 16, 0, ScreenRgba, sizeof(grid)};
    auto render = [&](int checks = 2) {
        auto current = [](void *state) -> int {
            return (*static_cast<int *>(state))-- > 0;
        };
        auto result = screen_underlay(top.data(), top.size(), region, source, scratch.data(),
                                      scratch.size(), current, &checks);
        assert(top == clean);

        return result ? result : top.data();
    };
    auto view = render();
    assert(view == scratch.data() && view[offset] == 10 && view[offset + 2] == 1 &&
           view[offset + 4] == 60 && view[offset + 8] == 0 && view[offset - 1] == 0);
    grid[2] = 11;
    assert(render()[offset] == 11);
    assert(render(0) == top.data() && render(1) == top.data());
    region.alpha = ScreenPremultiplied;
    assert(render()[offset + 4] == 110);
    region.alpha = ScreenAlphaUnknown;
    assert(render() == top.data());
    region.alpha = ScreenStraight;
    source.clockwise = 180;
    assert(render()[offset] == 60);
    source.clockwise = 90;
    assert(render() == top.data());
    region.width = 2;
    region.height = 3;
    assert(render()[offset] == 40);
    source.clockwise = 270;
    assert(render()[offset] == 30);
    source.clockwise = 45;
    assert(render() == top.data());
    source.clockwise = 90;
    --source.bytes;
    assert(render() == top.data());
    ++source.bytes;
    grid[3] = 254;
    assert(render() == top.data());
    grid[3] = 255;
    region.x = ~0u;
    assert(render() == top.data());
    region = {0, 0, width, height, ScreenStraight};
    source = {bottom.data(), width, height, stride, 0, ScreenBgra, pixel_bytes};
    assert(render()[pixel_bytes - 1] == 255 && render(1) == top.data());
    source.order = ScreenOrderUnknown;
    assert(render() == top.data());
}

void mask_control() {
    using voyemu::graphics::screen_mask;
    constexpr unsigned pitch = stride + 64;
    std::vector<std::byte> gl(pixel_bytes), screen(std::size_t(pitch) * height, std::byte{77});

    // Synthetic GL control only: asymmetric transparent, partial and opaque tiles.
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            auto *p = gl.data() + std::size_t(height - 1 - y) * stride + std::size_t(x) * 4;
            p[0] = std::byte{173};
            p[2] = std::byte{13};
            p[3] = std::byte(y < 120 && x < 160 ? 0 : x < 480 ? 128 : 255);
        }
    }

    const auto source = screen_mask(gl, width, height, stride, true);
    assert(source && source->transparent[0] == 19200 && source->partial[12] == 19200 &&
           source->opaque[3] == 19200 && source->rgb_above_alpha == 480 * height);
    assert(!screen_copy_rgba(screen.data(), stride - 1, gl.data(), width, height));
    assert(screen_copy_rgba(screen.data(), pitch, gl.data(), width, height));
    assert(screen[0] == std::byte{13} && screen[2] == std::byte{173} &&
           screen[stride] == std::byte{77});
    assert(screen_alpha_signature(screen.data(), pitch, width, height) == source->signature);
    auto raw = bmp(32, true);

    for (unsigned y = 0; y < height; ++y) {
        std::memcpy(raw.data() + 54 + std::size_t(y) * stride,
                    screen.data() + std::size_t(y) * pitch, stride);
    }

    const auto bytes = std::span<const std::byte>(raw).subspan(54);
    const auto mask = screen_mask(bytes, width, height, stride, false);
    assert(mask && mask->alpha_hash == source->alpha_hash && mask->signature == source->signature);
    const auto inverted = screen_mask(bytes, width, height, stride, true);
    assert(inverted && inverted->alpha_hash != source->alpha_hash);
    assert(!screen_mask(bytes.subspan(1), width, height, stride, false));
    assert(!screen_mask(bytes, width, height, stride - 1, false));
    const auto decoded = decode_screen_bmp(raw);
    assert(decoded[3] == std::byte{255} && raw[57] == std::byte{0});
    const auto checked = screen_mask(decoded, width, height, stride, false);
    assert(checked && checked->opaque[0] == 19200);
}
} // namespace

int main() try {
    mask_control();
    underlay_control();
    auto a = decode_screen_bmp(bmp(24, false));
    auto b = decode_screen_bmp(bmp(32, true));

    assert(a == b && a.size() == pixel_bytes && a[3] == std::byte{255} &&
           a[stride] == std::byte{1});
    auto malformed = bmp(24, false);
    malformed[0] = std::byte{0};
    rejects([&] {
        decode_screen_bmp(malformed);
    });
    malformed = bmp(24, false);
    put(malformed, 18, std::int32_t(960));
    rejects([&] {
        decode_screen_bmp(malformed);
    });
    malformed = bmp(32, true);
    malformed.pop_back();
    rejects([&] {
        decode_screen_bmp(malformed);
    });
    malformed = bmp(32, true);
    put(malformed, 30, std::uint32_t(3));
    rejects([&] {
        decode_screen_bmp(malformed);
    });
    auto path = std::filesystem::temp_directory_path() /
                ("voyemu-frame-test-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                 ".bgra");
    struct Cleanup {
        std::filesystem::path p;

        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};
    // Sessions archive a retired backing by rename; Windows refuses to delete a mapped file.
    const auto archived = std::filesystem::path(path.string() + ".archived");
    Cleanup archived_cleanup{archived};
    Reader missing(path);
    assert(!missing.read_latest());
    const auto nested = path / "frame.bgra";
    Reader missing_parent(nested);
    assert(!missing_parent.read_latest() && missing_parent.invalidated());
    invalidate(nested);
    rejects([&] {
        Writer no_parent(nested);
    });
    assert(!std::filesystem::exists(path));
    std::filesystem::create_directory(path);
    rejects([&] {
        Reader directory(path);
        directory.read_latest();
    });
    std::filesystem::remove(path);
    {
        Writer writer(path);
        Reader reader(path);
        assert(!reader.read_latest());
        writer.publish(a, 1, 100);
        auto first = reader.read_latest();
        assert(first && first->kind == FrameKind::original && first->sequence == 1 &&
               first->timestamp_ns == 100 && first->bgra == a);
        assert(!reader.read_latest(1));
        rejects([&] {
            Writer duplicate(path);
        });
        rejects([&] {
            writer.publish(a, 1, 200);
        });
        rejects([&] {
            writer.publish(std::span(a).first(7), 2, 200);
        });
        writer.publish(b, 2, 200);
        writer.publish(a, 3, 300);
        writer.publish(b, 4, 400, FrameKind::guest_composed);
        auto latest = reader.read_latest(1);
        assert(latest && latest->sequence == 4 && latest->bgra == b);
        Frame reusable;
        assert(reader.read_latest(reusable, 3) && reusable.sequence == 4 &&
               reusable.kind == FrameKind::guest_composed && reusable.timestamp_ns == 400 &&
               reusable.bgra == b);
        const auto first_allocation = reusable.bgra.data();
        assert(reader.read_latest(reusable, 0));
        const auto second_allocation = reusable.bgra.data();
        assert(first_allocation != second_allocation);

        for (std::uint64_t sequence = 5; sequence < 15; ++sequence) {
            auto &pixels = sequence % 2 ? a : b;
            writer.publish(pixels, sequence, sequence * 100);
            assert(reader.read_latest(reusable, sequence - 1) && reusable.sequence == sequence &&
                   reusable.timestamp_ns == sequence * 100 && reusable.bgra == pixels);
            assert(reusable.bgra.data() == first_allocation ||
                   reusable.bgra.data() == second_allocation);
        }

        assert(!reader.read_latest(reusable, 14) && reusable.sequence == 14 && reusable.bgra == b);
        // Inject an in-progress slot marker: no incomplete pixels may be returned.
        const std::uint64_t odd_stamp = 29, even_stamp = 28;
        const auto slot_offset = 128 + (14 % slots) * (64 + pixel_bytes);
        std::fstream backing(path, std::ios::binary | std::ios::in | std::ios::out);
        backing.seekp(slot_offset);
        backing.write(reinterpret_cast<const char *>(&odd_stamp), 8);
        backing.flush();
        assert(!reader.read_latest(13));
        assert(!reader.read_latest(reusable, 13) && reusable.sequence == 14 &&
               reusable.timestamp_ns == 1400 && reusable.bgra == b);
        backing.seekp(slot_offset);
        backing.write(reinterpret_cast<const char *>(&even_stamp), 8);
        backing.flush();
        assert(reader.read_latest(13));
        assert(reader.read_latest(reusable, 13) && reusable.bgra == b);
    }
    // A cached mapping must stop yielding the retired producer's last frame.
    Reader cached(path);
    assert(cached.invalidated());
    assert(cached.read_latest());
    assert(!cached.invalidated());
    assert(!cached.read_latest(14) && !cached.invalidated());
    const auto original_revision = cached.revision();
    Frame retained;
    assert(cached.read_latest(retained) && retained.sequence == 14);
    invalidate(path);
    assert(!cached.read_latest() && cached.invalidated() && cached.revision() > original_revision);
    assert(!cached.read_latest(retained) && retained.sequence == 14 &&
           retained.timestamp_ns == 1400);
    std::filesystem::rename(path, archived);
    assert(!cached.read_latest());
    invalidate(path);
    // A worker interrupted before publishing can leave this legacy staging file in the session.
    auto abandoned = path;
    abandoned += ".pending";
    Cleanup abandoned_cleanup{abandoned};
    std::ofstream(abandoned, std::ios::binary) << "incomplete backing";

    {
        Writer successor(path);
        assert(!cached.read_latest(14) && cached.invalidated());
        successor.publish(a, 1, 1500);
        // A successor starts a new sequence domain even when the caller retains its old cursor.
        auto restarted = cached.read_latest(14);
        assert(restarted && restarted->sequence == 1 && restarted->timestamp_ns == 1500 &&
               restarted->bgra == a && !cached.invalidated());
        assert(!cached.read_latest(1) && !cached.invalidated());
        assert(!successor.publish(b, 2, 1501, FrameKind::shared_display, 1502));
        assert(!cached.read_latest(2) && cached.invalidated() && !cached.read_latest());
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        successor.publish(b, 3, ns, FrameKind::shared_display, ns + 200000000);
        auto composed = cached.read_latest();
        assert(composed && composed->kind == FrameKind::shared_display);
        // Simulate a stalled worker whose last deadline is now in the past.
        // The unchanged cursor must not keep the old composite visible.
        std::fstream stale(path, std::ios::binary | std::ios::in | std::ios::out);
        const std::uint64_t elapsed = 1;
        stale.seekp(128 + (3 % slots) * (64 + pixel_bytes) + 40);
        stale.write(reinterpret_cast<const char *>(&elapsed), sizeof(elapsed));
        stale.flush();
        assert(stale && !cached.read_latest(3) && cached.invalidated());
        stale.close();
        successor.withdraw();
        assert(!cached.read_latest() && cached.invalidated());
        successor.publish(a, 4, ns);
        auto restored = cached.read_latest(3);
        assert(restored && restored->kind == FrameKind::original);
    }
    std::string abandoned_bytes;
    {
        std::ifstream pending(abandoned, std::ios::binary);
        std::getline(pending, abandoned_bytes);
    }
    assert(abandoned_bytes == "incomplete backing" &&
           std::filesystem::file_size(abandoned) == abandoned_bytes.size());
    // Replacement also reopens when a reader did not observe the missing-file gap.
    // Rename permits replacement while Windows readers still hold the old file open.
    const auto retired = std::filesystem::path(path.string() + ".retired");
    Cleanup retired_cleanup{retired};
    const auto previous_revision = cached.revision();
    std::filesystem::rename(path, retired);
    {
        Writer successor(path);
        successor.publish(b, 1, 1600);
        auto replaced = cached.read_latest(1);
        assert(replaced && replaced->timestamp_ns == 1600 && replaced->bgra == b &&
               cached.revision() > previous_revision && !cached.invalidated());
        assert(!cached.read_latest(1));
    }
    std::cout << "frame transport guards passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

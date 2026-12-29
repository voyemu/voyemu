#include "shared_display.hpp"
#include <iostream>
#include <stdexcept>

using namespace voyemu;
using namespace voyemu::graphics;
using namespace std::chrono_literals;

static void check(bool accepted) {
    if (!accepted) {
        throw std::runtime_error("unexpected shared display result");
    }
}

int main() try {
    constexpr std::size_t pitch = frames::stride + 64;
    std::vector<std::byte> la(pitch * frames::height, std::byte{255});
    std::vector<std::byte> base(frames::pixel_bytes), top(frames::pixel_bytes);
    const DisplayBinding binding{{5, 8, 21}, {3, 7, 13}, 1024};
    SharedDisplay display;
    unsigned flips = 0;
    std::vector<std::byte> output;
    auto flip = [&](std::span<const std::byte> frame, auto deadline) {
        check(deadline > DisplayClock::now());
        output.assign(frame.begin(), frame.end());
        ++flips;
    };
    auto planes = [&] {
        const auto now = DisplayClock::now();

        return std::array<DisplayPlane, 3>{
                {{cluster_overlay, binding.cluster, 10, 2, 1920, 720, frames::stride,
                  PlaneFormat::bgra, PlaneAlpha::premultiplied, now, now + 230ms, top},
                 {la_output, binding.android, 10, 12, 1920, 720, pitch, PlaneFormat::rgba,
                  PlaneAlpha::opaque, now, now + 220ms, la},
                 {cluster_base, binding.cluster, 11, 2, 1920, 720, frames::stride,
                  PlaneFormat::bgra, PlaneAlpha::straight, now, now + 210ms, base}}};
    };
    auto valid = [] {
        return true;
    };

    la[pitch + 2] = std::byte{11};
    la[pitch] = std::byte{44};
    base[0] = std::byte{45};
    base[3] = std::byte{128};
    top[0] = std::byte{10};
    top[3] = std::byte{128};
    top[6] = std::byte{99};
    top[7] = std::byte{255};
    const auto initial = planes();
    check(display.present(binding, initial, valid, flip));
    check(flips == 1 && output.size() == frames::pixel_bytes && output[0] == std::byte{85} &&
          output[3] == std::byte{255} && output[6] == std::byte{99} &&
          output[frames::stride] == std::byte{11} && output[frames::stride + 2] == std::byte{44});
    check(!display.present(binding, planes(), valid, flip));
    auto changed = initial;
    ++changed[1].commit;
    la[pitch] = std::byte{88};
    check(display.present(binding, changed, valid, flip));
    check(flips == 2 && output[frames::stride + 2] == std::byte{88});
    auto reject = [&](auto mutate) {
        auto p = changed;
        p[1].commit = 14;
        mutate(p);
        check(!display.present(binding, p, valid, flip) && flips == 2);
    };
    reject([](auto &p) {
        p[1].route = {0x7815, 4, 2, 2, 8, 2};
    });
    reject([](auto &p) {
        p[1].route.port = 2;
    });
    reject([](auto &p) {
        p[1].owner.incarnation++;
    });
    reject([](auto &p) {
        p[2].owner.generation++;
    });
    reject([](auto &p) {
        p[0].route = p[2].route;
    });
    reject([](auto &p) {
        p[2].commit++;
    });
    reject([](auto &p) {
        p[0].buffer = p[2].buffer;
    });
    reject([](auto &p) {
        p[0].width--;
    });
    reject([](auto &p) {
        p[1].stride = ~0u;
    });
    reject([](auto &p) {
        p[0].format = static_cast<PlaneFormat>(98);
    });
    reject([](auto &p) {
        p[0].alpha = static_cast<PlaneAlpha>(98);
    });
    reject([](auto &p) {
        p[1].pixels = p[1].pixels.subspan(1);
    });
    reject([](auto &p) {
        p[1].expires = p[1].sampled;
    });
    reject([](auto &p) {
        p[2].sampled += 5s;
    });
    reject([](auto &p) {
        p[1].commit = 11;
    });
    la[3] = std::byte{};
    reject([](auto &) {});
    la[3] = std::byte{255};
    top[0] = std::byte{129};
    reject([](auto &) {});
    top[0] = std::byte{10};
    unsigned checks = 0;
    reject([](auto &p) {
        ++p[0].buffer;
    });
    reject([](auto &p) {
        p[0].sampled += 1ns;
    });
    reject([](auto &p) {
        p[2].alpha = PlaneAlpha::opaque;
    });
    auto stopped = changed;
    stopped[1].commit = 14;
    check(!display.present(binding, std::span(stopped).subspan(1), valid, flip));
    check(!display.present(
            binding, stopped,
            [&] {
                return ++checks == 1;
            },
            flip));
    check(checks == 2 && flips == 2);
    display.revoke();
    check(!display.present(binding, stopped, valid, flip));
    auto next = binding;
    ++next.show;
    check(display.present(next, std::span(stopped).subspan(1), valid, flip));
    check(flips == 3 && output[0] == std::byte{150} && output[6] == std::byte{255});
    std::cout
            << "Synthetic QDI: Z5/7/8, stride, alpha, changes, independent owners, stale, rear, STOP OK\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

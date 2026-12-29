#pragma once
#include "ivicast.hpp"
#include <cassert>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace voyemu {
struct CastFixture {
    IviCastMonitor monitor;
    using Clock = std::chrono::steady_clock;
    using Wire = std::function<void(bool, const std::vector<std::uint8_t> &)>;
    Wire wire;
    Clock::time_point now = Clock::now();
    unsigned sequence[2]{400, 300};
    std::uint16_t client_port = 0x1234;
    CastPeer remote = CastPeer::tap;
    // Set before packet() to emit a QNX segment that acknowledges an exact byte
    // position of the Android stream instead of everything sent so far.
    std::optional<std::uint32_t> forced_ack;
    std::array<std::uint64_t, 5> page{0x3147494d484956ULL, 18, 99, 1, 0};

    void sample() {
        monitor.sample(
                [&](auto address, auto &out) {
                    assert(address == 0x40001000);
                    out = page;

                    return true;
                },
                now);
    }

    void packet(bool qnx, unsigned flags, std::vector<std::uint8_t> bytes) {
        std::vector<std::uint8_t> frame(54);
        auto put = [&](unsigned at, unsigned value) {
            for (unsigned i = 0; i < 4; ++i) {
                frame[at + 3 - i] = static_cast<std::uint8_t>(value >> (8 * i));
            }
        };
        frame[12] = 8;
        frame[14] = 0x45;
        frame[17] = static_cast<std::uint8_t>(40 + bytes.size());
        frame[23] = 6;
        put(26, qnx ? static_cast<unsigned>(remote) : 0xac106415);
        put(30, qnx ? 0xac106415 : static_cast<unsigned>(remote));
        put(34, qnx ? 0x00500000u | client_port : (unsigned(client_port) << 16) | 80u);
        put(38, sequence[qnx]);
        put(42, sequence[!qnx]);

        if (qnx && forced_ack) {
            put(42, *forced_ack);
            forced_ack.reset();
        }

        sequence[qnx] += static_cast<unsigned>(bytes.size()) + ((flags & 2) != 0);
        frame[46] = 0x50;
        frame[47] = static_cast<std::uint8_t>(flags);
        frame.insert(frame.end(), bytes.begin(), bytes.end());

        if (wire) {
            wire(qnx, frame);

            return;
        }

        monitor.ethernet(frame, qnx, now);
    }

    explicit CastFixture(Wire send = {}, CastTrace::Sink sink = {})
        : monitor(sink), wire(std::move(send)) {
        monitor.announce("QIVI 40001000 18 99");
        sample();
        connect();
    }

    void connect() {
        packet(false, 2, {});
        packet(true, 18, {});
        packet(false, 16, {10, 16, 0, 0, 2, 0x67, 1, 0, 13});
        packet(true, 16, {10, 32, 0, 0, 4, 0x87, 0, 0, 0, 0, 13});
    }

    static std::vector<std::uint8_t> request() {
        return {10, 32, 43, 0, 15, 0x80, 1, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 13};
    }

    static std::vector<std::uint8_t> receipt(std::uint8_t seq = 43) {
        return {10, 16, seq, 0, 13, 0x60, 0, 0, 4, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 13};
    }

    void open() {
        const auto bytes = request();
        packet(true, 16, {bytes.begin(), bytes.begin() + 4});
        packet(true, 16, {bytes.begin() + 4, bytes.end()});
    }

    void sync() {
        packet(false, 16, {10, 16, 0, 0, 13, 0x60, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 13});
    }

    void ready(std::uint8_t seq = 43, bool ack = true, bool partial = false) {
        packet(false, 16, receipt(seq));

        if (ack) {
            // A partial ACK covers only the first 10 of the 20 readyToShow bytes.
            if (partial) {
                forced_ack = sequence[0] - 10;
            }

            packet(true, 16, {});
        }
    }

    IviCastEvidence event(unsigned n) {
        ++page[3];
        page[4] = n;
        sample();

        return monitor.current(1, now);
    }
};
} // namespace voyemu

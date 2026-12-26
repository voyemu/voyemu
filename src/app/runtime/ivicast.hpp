#pragma once
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <span>
#include <string_view>

namespace voyemu {
// This is evidence of processing, not a Screen receipt. No guest addresses,
// text or application payload leave the owned relay.
struct IviCastEvidence {
    std::uint64_t link{}, connection{}, request{}, pid{}, generation{}, event{};
    unsigned sequence{}, view{};
    bool operator==(const IviCastEvidence &) const = default;
};

class IviCastMonitor {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Bytes = std::span<const std::uint8_t>;
    struct Stream {
        std::uint32_t next{};
        unsigned used{}, length{};
        std::array<std::uint8_t, 20> prefix{};
    } directions[2];
    std::uint64_t address{}, pid{}, generation{}, beat{}, event{}, baseline{}, connection{},
            request{};
    unsigned port{}, client{}, seq{}, view{};
    std::uint32_t receipt_end{};
    bool acknowledged{};
    bool duplicate{}, synced{}, established{}, armed{}, ready{}, answered{}, waiting{};
    Time pulse{}, reply{}, opened{};

    void cancel() {
        armed = ready = answered = acknowledged = false;
    }

    void disconnect() {
        cancel();
        synced = established = waiting = false;
        port = 0;
        reply = {};
    }

    void message(bool from_qnx, const Stream &s, Time now) {
        const auto &b = s.prefix;

        if (!from_qnx && b[5] == 0x67) {
            if (s.length != 9 || b[6] != 1) {
                return disconnect();
            }

            waiting = true;
        } else if (from_qnx && (b[5] == 0x87 || b[5] == 0x86) && waiting) {
            waiting = false;
            reply = now;
        } else if (from_qnx && b[5] == 0x80) {
            cancel();
            ++request;

            // Consume precisely the NEXT processing transition from Gauge. An
            // already-active NAV is never re-used, even on an 8-bit wrap.
            if (s.length == 20 && b[6] == 1 && b[7] != 1 && (b[8] == 1 || b[8] == 4) && beat &&
                now - pulse < std::chrono::milliseconds(250) && (!event || (event & 7))) {
                seq = b[2];
                view = b[8];
                baseline = event >> 3;
                armed = true;
                opened = now;
            }
        } else if (!from_qnx && b[5] == 0x60 && armed) {
            // Only the exact readyToShow reply, never presentation or ready().
            if (s.length == 20 && !b[11] && b[7] == 2 && !b[6] && !b[8]) {
                return; // txn3 syncReadyState(1), not the txn5 readiness receipt
            }

            if (ready || s.length != 20 || b[2] != seq || b[8] != view || b[11] != 1) {
                cancel();

                return;
            }

            for (unsigned i = 6; i < 19; ++i) {
                if (i != 8 && i != 11 && b[i]) {
                    return cancel();
                }
            }

            receipt_end = s.next;
            ready = true;
        }
    }

    static unsigned word(Bytes b, unsigned i) {
        return (unsigned(b[i]) << 8) | b[i + 1];
    }

    static unsigned wide(Bytes b, unsigned i) {
        return (word(b, i) << 16) | word(b, i + 2);
    }

public:
    void announce(std::string_view line) {
        if (!line.starts_with("QIVI ")) {
            return;
        }

        if (address) {
            duplicate = true;

            return cancel();
        }

        line.remove_prefix(5);

        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }

        auto take = [&](std::uint64_t &out, int radix) {
            const auto last = line.data() + line.size();
            // from_chars parses [first, last) and needs no null terminator behind the passed range.
            // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
            const auto field = std::from_chars(line.data(), last, out, radix);

            if (field.ec != std::errc{} || !out || (field.ptr != last && *field.ptr != ' ')) {
                return false;
            }

            line.remove_prefix(field.ptr - line.data() + (field.ptr != last));

            return true;
        };
        duplicate = duplicate || !take(address, 16) || (address & 4095) ||
                    address < 0x40000000ULL || address >= 0x240000000ULL || !take(pid, 10) ||
                    pid > 0x7fffffff || !take(generation, 10) || !line.empty();
    }

    // Single aligned release stores by HMIG. A busy callback revokes the old
    // lease immediately. A skipped, repeated or regressing transition cannot
    // start a show. A still page cannot renew itself by being read again.
    template <class Read> void sample(Read read, Time now) {
        std::array<std::uint64_t, 5> page{};

        if (!address || duplicate || !read(address, page) || page[0] != 0x3147494d484956ULL ||
            page[1] != pid || page[2] != generation || !page[3] || page[3] < beat ||
            (page[4] >> 3) < (event >> 3)) {
            if (beat) {
                duplicate = true;
            }

            return cancel();
        }

        if ((beat && now - pulse >= std::chrono::milliseconds(250)) ||
            (armed && reply == Time{} && now - opened >= std::chrono::milliseconds(3500))) {
            cancel();
        }

        if (beat != page[3]) {
            pulse = now;
            beat = page[3];
        }

        if (page[4] != event) {
            event = page[4];

            if (!armed || answered || (event >> 3) != baseline + 1 || (event & 7) > 1) {
                return cancel();
            }

            answered = (event & 7) == 1;
        }

        if ((armed && !(acknowledged && answered) &&
             now - opened >= std::chrono::milliseconds(3500)) ||
            (reply != Time{} && now - reply >= std::chrono::milliseconds(3500))) {
            cancel();
        }
    }

    IviCastEvidence current(std::uint64_t link, Time now) const {
        if (duplicate || !established || !acknowledged || !answered || !link || reply == Time{} ||
            now - reply >= std::chrono::milliseconds(3500) ||
            now - pulse >= std::chrono::milliseconds(250)) {
            return {};
        }

        return {link, connection, request, pid, generation, event, seq, view};
    }

    Time heartbeat() const {
        return pulse;
    }

    void lost() {
        disconnect();
    }

    // Observe only the two directions of the stock CanBus -> ivcd TCP flow.
    // Keep the framing cursor and at most one fixed-size header per direction;
    // never cache or forward other card contents. No mid-stream resync.
    void ethernet(Bytes b, bool from_qnx, Time now) {
        if (b.size() < 34 || word(b, 12) != 0x0800 || b[23] != 6 ||
            wide(b, from_qnx ? 26 : 30) != 0xac106416) {
            return;
        }

        const auto ip = 4u * (b[14] & 15), length = word(b, 16);

        if (b[14] >> 4 != 4 || (word(b, 20) & 0x3fff) || ip < 20 || length < ip + 20 ||
            length + 14 > b.size()) {
            return disconnect();
        }

        auto tcp = b.subspan(14 + ip, length - ip);

        if (word(tcp, from_qnx ? 0 : 2) != 80) {
            return;
        }

        const auto peer = wide(b, from_qnx ? 30 : 26), service = word(tcp, from_qnx ? 2 : 0);
        const auto header = 4u * (tcp[12] >> 4), number = wide(tcp, 4);
        const auto flags = tcp[13];

        if (header < 20 || header > tcp.size() || (flags & 5)) {
            return disconnect();
        }

        if (!from_qnx && (flags & 18) == 2) {
            disconnect();
            client = peer;
            port = service;
            directions[0] = {number + 1};
            directions[1] = {};

            return;
        }

        if (!port || peer != client || service != port) {
            return disconnect();
        }

        if (from_qnx && (flags & 18) == 18 && !synced && wide(tcp, 8) == directions[0].next) {
            directions[1].next = number + 1;
            synced = true;

            return;
        }

        if (!synced || (flags & 2) || !(flags & 16)) {
            return disconnect();
        }

        if (!established) {
            if (from_qnx || number != directions[0].next || wide(tcp, 8) != directions[1].next) {
                return disconnect();
            }

            ++connection;
            established = true;
        }

        // A submission is not a receipt. Require the opposite TCP endpoint to
        // acknowledge all readyToShow bytes on this stream (including wrap).
        if (from_qnx && ready && !acknowledged && number == directions[1].next) {
            const auto distance = wide(tcp, 8) - receipt_end;
            acknowledged = distance <= directions[0].next - receipt_end;
        }

        if (header == tcp.size()) {
            return;
        }

        auto &s = directions[from_qnx];

        if (number != s.next) {
            return disconnect();
        }

        for (auto byte : tcp.subspan(header)) {
            ++s.next;

            if (s.used < s.prefix.size()) {
                s.prefix[s.used] = byte;
            }

            if (++s.used == 5) {
                s.length = word(s.prefix, 3) + 7;

                if (s.prefix[0] != 10 || s.prefix[1] != (from_qnx ? 32 : 16) || s.length < 9 ||
                    s.length > 65536) {
                    return disconnect();
                }
            }

            if (s.used == s.length) {
                if (byte != 13) {
                    return disconnect();
                }

                message(from_qnx, s, now);
                s.used = s.length = 0;
            }
        }
    }
};
} // namespace voyemu

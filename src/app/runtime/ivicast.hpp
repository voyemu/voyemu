#pragma once
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace voyemu {
// Passive filters only. The diagnostic tap address does not identify the dedicated OEM peer.
enum class CastPeer : unsigned {
    tap = 0xac106416,      // 172.16.100.22
    dedicated = 0xac106829 // 172.16.104.41
};

// Private to the relay and the live reader. Never serialize into IPC or diagnostics.
struct CastStream {
    unsigned client{}, port{};
    std::uint64_t show{}, ready{};
    bool operator==(const CastStream &) const = default;
};
struct CastRoundTrip {
    std::uint64_t ping{}, pong{};
    bool operator==(const CastRoundTrip &) const = default;
};
struct IviCastEvidence {
    std::uint64_t link{}, connection{}, request{}, pid{}, generation{}, event{};
    unsigned sequence{}, view{};
    CastStream stream{};
    CastRoundTrip trip{};
    std::uint64_t recovery{};
    bool operator==(const IviCastEvidence &) const = default;

    bool same_show(IviCastEvidence other) const {
        other.trip = trip; // Ordinary heartbeat progress does not replace a show.
        other.recovery = recovery;

        return *this == other;
    }
};

// Only fixed categories and the host request ordinal cross this boundary.
struct CastTrace {
    using Sink = void (*)(std::uint64_t, std::string_view, std::string_view) noexcept;
    Sink sink{};
    struct Channel {
        std::string stage;
        std::uint64_t ordinal{};
        std::string state{};
    } qivi{"qivi"}, heartbeat{"heartbeat"}, start{"start"}, show{"show"}, flag{"flag7"},
            receipt{"receipt"}, sequence{"seq"}, ack{"ack"}, gate{"gate"}, pull{"pull"},
            result{"result"};

    void change(Channel &last, std::uint64_t ordinal, std::string_view state) {
        if (sink && (last.ordinal != ordinal || std::string_view(last.state) != state)) {
            // Own the text before advancing the ordinal; the sink receives the stored copy.
            last.state = std::string(state);
            last.ordinal = ordinal;
            sink(ordinal, last.stage, last.state);
        }
    }
};

class IviCastMonitor {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Bytes = std::span<const std::uint8_t>;
    struct Stream {
        std::uint32_t next{};
        std::uint64_t bytes{};
        unsigned used{}, length{};
        std::array<std::uint8_t, 20> prefix{};
        // Private, direction-local tail. Never expose these bytes in evidence or diagnostics.
        std::array<std::uint8_t, 128> tail{};

        bool repeated(std::uint32_t number, Bytes payload) const {
            // Modular subtraction also covers a range spanning SEQ zero. Both ends must
            // be in the retained interval; neither gaps nor overlapping new data qualify.
            const std::uint32_t back = next - number;

            if (back > tail.size() || back > bytes || payload.size() > back) {
                return false;
            }

            auto offset = bytes - back;

            for (auto byte : payload) {
                if (tail[offset++ % tail.size()] != byte) {
                    return false;
                }
            }

            return true;
        }
    } directions[2];
    std::uint64_t address{}, pid{}, generation{}, beat{}, event{}, baseline{}, connection{},
            request{};
    unsigned port{}, client{}, seq{}, view{};
    std::uint32_t receipt_end{};
    std::uint64_t ping{}, show_bytes{}, ready_bytes{}, recovery{};
    CastRoundTrip trip;
    // Four scheduled sends fit within the 3500 ms supervision window.
    std::array<std::uint32_t, 4> ping_ends{};
    unsigned outstanding{}, front{};
    bool invalid{};
    bool acknowledged{};
    bool duplicate{}, synced{}, established{}, armed{}, ready{}, answered{}, waiting{};
    Time pulse{}, reply{}, opened{};

    mutable CastTrace trace;
    CastPeer endpoint = CastPeer::tap;

    void cancel(std::string_view reason) {
        if (armed) {
            trace.change(trace.gate, request, reason);
        }

        armed = ready = answered = acknowledged = false;
    }

    void disconnect() {
        cancel("disconnected");
        synced = established = waiting = false;
        directions[0] = directions[1] = {};
        port = 0;
        reply = {};
        trip = {};
        outstanding = front = 0;
        recovery = 0;
        invalid = false;
    }

    // Explain the result after the stock checks; never decide admission here.
    std::string_view show_state(const Stream &s, Time now) const {
        if (armed) {
            return "armed";
        }

        if (s.length != 22 || s.prefix[6] != 1) {
            return s.length != 22 ? "length" : "not_open";
        }

        if (s.prefix[7] == 1) {
            return "flag7";
        }

        if (s.prefix[8] != 1 && s.prefix[8] != 4) {
            return "view";
        }

        if (!beat) {
            return "no_heartbeat";
        }

        return now - pulse >= std::chrono::milliseconds(250) ? "stale" : "busy";
    }

    std::string_view pending_state(std::uint64_t link, Time now) const {
        if (duplicate || !established || !link) {
            return duplicate ? "disabled" : "no_link";
        }

        if (!ready || !acknowledged) {
            return ready ? "wait_ack" : "wait_reply";
        }

        if (!answered) {
            return "wait_start";
        }

        return reply == Time{} || now - reply >= std::chrono::milliseconds(3500) ? "keepalive"
                                                                                 : "stale";
    }

    void message(bool from_qnx, const Stream &s, Time now, std::uint32_t ack) {
        const auto &b = s.prefix;

        if (!from_qnx && b[5] == 0x67) {
            if (s.length != 9 || b[6] != 1) {
                return disconnect();
            }

            waiting = true;

            if (outstanding == ping_ends.size()) {
                invalid = true;

                return;
            }

            ping_ends[(front + outstanding) % ping_ends.size()] = s.next;
            ping = ++outstanding == 1 ? s.bytes : 0;

            if (!ping) {
                trip = {};
                ++recovery;
            }
        } else if (from_qnx && (b[5] == 0x87 || b[5] == 0x86)) {
            // Keep legacy keepalive timing independent of the private proof.
            if (waiting) {
                reply = now;
                waiting = false;
            }

            if (!outstanding) {
                invalid = true;

                return;
            }

            const auto end = ping_ends[front];
            invalid |= ack - end > directions[0].next - end;
            front = (front + 1) % ping_ends.size();
            --outstanding;

            // Even the last reply in an overlap only settles debt, never proves ownership.
            if (ping) {
                trip = {ping, s.bytes};
            }
        } else if (from_qnx && b[5] == 0x80) {
            cancel("superseded");
            ++request;

            // Consume precisely the NEXT processing transition from Gauge. An
            // already-active NAV is never re-used, even on an 8-bit wrap.
            // ivcd sends a 22-byte request; the CanBus 0x60 reply is only 20 bytes.
            if (s.length == 22 && b[6] == 1 && b[7] != 1 && (b[8] == 1 || b[8] == 4) && beat &&
                now - pulse < std::chrono::milliseconds(250) && (!event || (event & 7))) {
                show_bytes = s.bytes;
                seq = b[2];
                view = b[8];
                baseline = event >> 3;
                armed = true;
                opened = now;
            }

            if (trace.sink) {
                trace.change(trace.show, request, s.length == 22 ? "seen22" : "wrong_length");
                trace.change(trace.flag, request,
                             s.length != 22 || b[6] != 1 ? "not_checked"
                             : b[7] == 1                 ? "reject"
                                                         : "pass");
                trace.change(trace.gate, request, show_state(s, now));

                if (armed) {
                    trace.change(trace.start, request, "waiting_next");
                }
            }
        } else if (!from_qnx && b[5] == 0x60 && !armed) {
            trace.change(trace.receipt, request, s.length == 20 ? "unarmed20" : "unarmed_other");
        } else if (!from_qnx && b[5] == 0x60 && armed) {
            // Only the exact readyToShow reply, never presentation or ready().
            if (s.length == 20 && !b[11] && b[7] == 2 && !b[6] && !b[8]) {
                trace.change(trace.receipt, request, "sync20");

                return; // txn3 syncReadyState(1), not the txn5 readiness receipt
            }

            trace.change(trace.receipt, request, s.length == 20 ? "seen20" : "wrong_length");
            trace.change(trace.sequence, request,
                         ready || s.length != 20 ? "not_checked"
                         : b[2] == seq           ? "match"
                                                 : "mismatch");

            if (ready || s.length != 20 || b[2] != seq || b[8] != view || b[11] != 1) {
                cancel(ready ? "duplicate_reply" : "invalid_reply");

                return;
            }

            for (unsigned i = 6; i < 19; ++i) {
                if (i != 8 && i != 11 && b[i]) {
                    return cancel("invalid_reply");
                }
            }

            ready_bytes = s.bytes;
            receipt_end = s.next;
            ready = true;
            trace.change(trace.ack, request, "unseen");
        }
    }

    static unsigned word(Bytes b, unsigned i) {
        return (unsigned(b[i]) << 8) | b[i + 1];
    }

    static unsigned wide(Bytes b, unsigned i) {
        return (word(b, i) << 16) | word(b, i + 2);
    }

public:
    IviCastMonitor() = default;

    explicit IviCastMonitor(CastTrace::Sink sink) {
        trace.sink = sink;
    }

    void announce(std::string_view line) {
        if (!line.starts_with("QIVI ")) {
            return;
        }

        if (address) {
            duplicate = true;

            trace.change(trace.qivi, request, "duplicate");

            return cancel("duplicate_qivi");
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
        trace.change(trace.qivi, request, duplicate ? "invalid" : "seen");
    }

    // Single aligned release stores by HMIG. A busy callback revokes the old
    // lease immediately. A skipped, repeated or regressing transition cannot
    // start a show. A still page cannot renew itself by being read again.
    template <class Read> void sample(Read read, Time now) {
        std::array<std::uint64_t, 5> page{};

        if (!address || duplicate || !read(address, page) || page[0] != 0x3147494d484956ULL ||
            page[1] != pid || page[2] != generation || !page[3] || page[3] < beat ||
            (page[4] >> 3) < (event >> 3)) {
            if (trace.sink) {
                trace.change(trace.heartbeat, request,
                             duplicate  ? "disabled"
                             : !address ? "unseen"
                                        : "invalid_page");
            }

            if (beat) {
                duplicate = true;
            }

            return cancel("page_unavailable");
        }

        if ((beat && now - pulse >= std::chrono::milliseconds(250)) ||
            (armed && reply == Time{} && now - opened >= std::chrono::milliseconds(3500))) {
            cancel(beat && now - pulse >= std::chrono::milliseconds(250) ? "stale"
                                                                         : "no_keepalive");
        }

        if (beat != page[3]) {
            pulse = now;
            beat = page[3];
        }

        if (trace.sink) {
            trace.change(trace.heartbeat, request,
                         now - pulse >= std::chrono::milliseconds(250) ? "stale" : "fresh");
        }

        if (page[4] != event) {
            event = page[4];
            const auto state = event & 7;
            trace.change(trace.start, request,
                         !state       ? "busy"
                         : state == 1 ? "nav"
                         : state == 3 ? "stop"
                                      : "other");

            if (!armed || answered || (event >> 3) != baseline + 1 || (event & 7) > 1) {
                return cancel(answered                       ? "replaced"
                              : (event >> 3) != baseline + 1 ? "gap"
                                                             : "not_nav");
            }

            answered = (event & 7) == 1;
        }

        if ((armed && !(acknowledged && answered) &&
             now - opened >= std::chrono::milliseconds(3500)) ||
            (reply != Time{} && now - reply >= std::chrono::milliseconds(3500))) {
            cancel("timeout");
        }
    }

    IviCastEvidence current(std::uint64_t link, Time now) const {
        if (trace.sink) {
            if (!address && !duplicate) {
                trace.change(trace.qivi, request, "unseen");
            }

            if (!request) {
                trace.change(trace.gate, request, "show_unseen");
            }
        }

        if (duplicate || !established || !acknowledged || !answered || !link || reply == Time{} ||
            now - reply >= std::chrono::milliseconds(3500) ||
            now - pulse >= std::chrono::milliseconds(250)) {
            if (trace.sink && armed) {
                trace.change(trace.gate, request, pending_state(link, now));
            }

            return {};
        }

        trace.change(trace.gate, request, "available");

        return {link,
                connection,
                request,
                pid,
                generation,
                event,
                seq,
                view,
                {client, port, show_bytes, ready_bytes},
                invalid ? CastRoundTrip{} : trip,
                recovery};
    }

    Time heartbeat() const {
        return pulse;
    }

    void lost() {
        disconnect();
    }

    void select(CastPeer peer) {
        if (endpoint != peer) {
            disconnect();
            endpoint = peer;
        }
    }

    // Observe only the two directions of the stock CanBus -> ivcd TCP flow.
    // Retain only framing state and a bounded retransmission window. No mid-stream resync.
    void ethernet(Bytes b, bool from_qnx, Time now) {
        if (b.size() < 34 || word(b, 12) != 0x0800 || b[23] != 6 ||
            wide(b, from_qnx ? 26 : 30) != static_cast<unsigned>(endpoint)) {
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

        if (header < 20 || header > tcp.size()) {
            return disconnect();
        }

        if (flags & 5) {
            // A delayed, payload-free FIN/RST for another tuple cannot close this flow
            // or acknowledge its bytes. Never continue through a close on our tuple.
            if (port && (peer != client || service != port) && !(flags & 2) &&
                header == tcp.size()) {
                return;
            }

            return disconnect();
        }

        if (!from_qnx && (flags & 18) == 2) {
            disconnect();
            client = peer;
            port = service;
            directions[0].next = number + 1;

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

        auto &s = directions[from_qnx];
        const auto payload = tcp.subspan(header);

        if (!payload.empty() && number != s.next) {
            if (s.repeated(number, payload)) {
                return; // Not even an updated ACK is evidence on a repeated range.
            }

            return disconnect();
        }

        // A submission is not a receipt. Require the opposite TCP endpoint to
        // acknowledge all readyToShow bytes on this stream (including wrap).
        if (from_qnx && ready && !acknowledged && number == directions[1].next) {
            const auto distance = wide(tcp, 8) - receipt_end;
            acknowledged = distance <= directions[0].next - receipt_end;
            trace.change(trace.ack, request, acknowledged ? "covered" : "not_covered");
        }

        for (auto byte : payload) {
            s.tail[s.bytes % s.tail.size()] = byte;
            ++s.next;
            ++s.bytes;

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

                message(from_qnx, s, now, wide(tcp, 8));

                if (!established) {
                    return;
                }

                s.used = s.length = 0;
            }
        }
    }
};
} // namespace voyemu

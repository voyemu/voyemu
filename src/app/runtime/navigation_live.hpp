#pragma once
#include "ivicast.hpp"
#include "navigation_admission.hpp"
#include <mutex>
#include <set>

namespace voyemu {
// Serialized with the relay, not the Android reader. STOP, a lost connection
// or a dead observer retire the backing even while ADB is blocked.
class LiveNavigation {
    std::mutex mutex;
    IviCastEvidence current;
    std::optional<media::NavigationKey> last;
    std::string source, owners;
    std::uint64_t request{};
    bool spent{};
    navi::DisplayLease display_{};
    media::ReadClock::time_point renewed{}, expires{};
    NavigationGeneration feed;

    // One warm-up per TCP incarnation. A static tuple and transcript are replayable, even
    // when both ordinals happen to be equal. Require a new, independently counted round trip
    // after an empty nonblocking read on the same channel, inside the same monitored flow.
    struct Probe {
        std::string source, boot;
        std::uint64_t android{}, ivc{}, drains{};
        IviCastEvidence cast;
    };
    std::optional<Probe> pending;
    IviCastEvidence accepted;
    std::set<std::string> retired;
    bool versioned{}, proved{};

    struct Progress {
        CastRoundTrip trip;
        std::uint64_t at_ping{}, drains{};
    };

    std::optional<Progress> progress(const Json &p) const {
        const auto &stream = current.stream;

        if (!p.is_array() || p.size() != 8 ||
            !std::all_of(p.begin(), p.end(),
                         [](const Json &n) {
                             return n.is_number_unsigned() && n <= INT64_MAX;
                         }) ||
            p[0] != stream.client || p[1] != stream.port || p[2] != stream.show ||
            p[3] != stream.ready || p[6] > p[7]) {
            return {};
        }

        return Progress{{p[4], p[5]}, p[6], p[7]};
    }

    bool stream_matches(const AdmissionMeasurements &m, const media::NavigationKey &key,
                        const IviCastEvidence &before, CastRoundTrip &observed) {
        const auto &history = m.history;
        const auto &nav = history.at("navigation");
        const bool same = last && accepted.link == current.link &&
                          accepted.connection == current.connection;

        if (!history.contains("stream_v1") && !nav.contains("stream_after")) {
            return !versioned && key.ivc == current.connection;
        }

        versioned = true;

        if (!history.contains("stream_v1") || !nav.contains("stream_after") || !current.trip.ping ||
            !current.trip.pong || !current.stream.client || !current.stream.port ||
            !current.stream.show || !current.stream.ready ||
            history.at("source_instance") != m.instance || retired.contains(m.instance)) {
            return false;
        }

        const auto a = progress(history.at("stream_v1")), b = progress(nav.at("stream_after"));

        if (!a || !b || a->drains > b->drains || a->trip.ping > b->trip.ping ||
            a->trip.pong > b->trip.pong || a->at_ping > b->at_ping ||
            (a->trip == b->trip && a->at_ping != b->at_ping)) {
            return false;
        }

        observed = b->trip;

        if (last && source == m.instance &&
            (last->android_generation != key.android_generation ||
             last->android_boot != key.android_boot)) {
            return false;
        }

        if (same && (last->ivc != key.ivc || source != m.instance ||
                     accepted.stream.client != current.stream.client ||
                     accepted.stream.port != current.stream.port ||
                     accepted.generation != current.generation || accepted.pid != current.pid)) {
            return false;
        }

        if (before.recovery != current.recovery) {
            return false;
        }

        if (same && proved && accepted.recovery == current.recovery) {
            // A reply may cross the frame read or still be queued on Android. Allow only
            // measured frontiers of this flow, never an arbitrary matching pair of ordinals.
            const auto measured = [&](CastRoundTrip trip) {
                return trip == accepted.trip || trip == before.trip || trip == current.trip;
            };

            return measured(a->trip) && measured(b->trip);
        }

        if (last && !same &&
            (accepted.link != current.link || accepted.connection >= current.connection ||
             (source == m.instance ? key.ivc <= last->ivc : retired.size() >= 256))) {
            return false;
        }

        if (before.trip != current.trip || a->trip != current.trip || b->trip != current.trip) {
            return false;
        }

        if (!pending) {
            pending = Probe{m.instance, key.android_boot, key.android_generation,
                            key.ivc,    b->drains,        current};

            return false;
        }

        const auto &start = *pending;

        return start.cast.same_show(current) && start.source == m.instance &&
               start.boot == key.android_boot && start.android == key.android_generation &&
               start.ivc == key.ivc && a->at_ping > start.drains &&
               current.trip.ping > start.cast.trip.ping &&
               current.trip.pong > start.cast.trip.pong &&
               current.trip.ping > current.stream.ready && current.trip.pong > current.stream.show;
    }

    bool expired() const {
        const auto now = media::ReadClock::now();

        return now - renewed >= admission_max_age || (feed.binding() && now >= expires);
    }

    bool reject() {
        spent = spent || feed.binding().has_value() || display_.show;
        display_ = {};
        feed.revoke();

        return false;
    }

public:
    const std::filesystem::path &backing() const {
        return feed.backing;
    }

    LiveNavigation(std::filesystem::path path, std::string session, std::uint64_t generation,
                   bool shared = false)
        : feed(std::move(path), std::move(session), generation, shared) {}

    navi::Import import_display(const navi::DisplayInputs &inputs) {
        navi::DisplayLease lease;
        {
            std::lock_guard lock(mutex);

            if (spent || expired() || !display_.show) {
                reject();

                return navi::Import::lost;
            }

            lease = display_;
        }
        // STOP can retire the lease while acquiring or copying either client.
        navi::Import result = navi::Import::lost;

        try {
            result = feed.import_display(lease, inputs);
        } catch (...) {
            std::lock_guard lock(mutex);

            if (display_ == lease) {
                reject();
            }

            throw;
        }

        std::lock_guard lock(mutex);

        if (display_ != lease) {
            return navi::Import::lost;
        }

        if (result == navi::Import::lost || result == navi::Import::missing || expired()) {
            reject();

            return result == navi::Import::missing ? result : navi::Import::lost;
        }

        return result;
    }

    void observe(IviCastEvidence next) {
        std::lock_guard lock(mutex);

        if (current.same_show(next) && current.request &&
            (expired() || (versioned && (next.recovery != current.recovery ||
                                         next.trip.ping < current.trip.ping ||
                                         next.trip.pong < current.trip.pong)))) {
            spent = true;
            reject();
        }

        renewed = media::ReadClock::now();

        if (current.same_show(next)) {
            current = next;

            return;
        }

        pending.reset();
        reject();
        current = next;
        spent = !next.request || next.request <= request;
        request = std::max(request, next.request);
    }

    IviCastEvidence snapshot(std::uint64_t *observed = nullptr) {
        std::lock_guard lock(mutex);

        if (current.request && expired()) {
            spent = true;
            reject();
        }

        if (observed) {
            *observed = current.request;
        }

        return spent ? IviCastEvidence{} : current;
    }

    IviCastEvidence pull_snapshot(CastTrace &trace) {
        if (!trace.sink) {
            return snapshot();
        }

        std::uint64_t observed{};
        const auto cast = snapshot(&observed);
        trace.change(trace.pull, observed,
                     cast.request ? "enter"
                     : observed   ? "spent"
                                  : "no_evidence");

        return cast;
    }

    bool lease_display(const IviCastEvidence &before, std::uint64_t generation,
                       std::uint64_t android_pid, std::uint64_t nonce) {
        std::lock_guard lock(mutex);
        const auto ns = [](auto time) {
            return static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch())
                            .count());
        };
        const auto now = ns(media::ReadClock::now());

        if (spent || expired() || !current.request || !current.same_show(before) || !current.link ||
            !current.connection || !current.generation || !current.pid ||
            (current.event & 7) != 1 || (current.view != 1 && current.view != 4) || !generation ||
            !android_pid || !nonce || feed.binding() ||
            (display_.show &&
             (display_.android_pid != android_pid || display_.android_generation != generation ||
              display_.screen_nonce != nonce || now >= display_.expires_ns))) {
            return reject();
        }

        display_ = {current.request,
                    generation,
                    android_pid,
                    nonce,
                    display_.show ? display_.opened_ns : now,
                    ns(renewed + admission_max_age)};
        feed.display(display_);

        return true;
    }

    bool revoke() {
        std::lock_guard lock(mutex);
        const bool active = feed.binding().has_value() || display_.show;

        reject();

        return active;
    }

    void close() {
        std::lock_guard lock(mutex);

        current = {};
        display_ = {};
        spent = true;
        feed.close();
    }

    std::optional<media::NavigationBinding> binding() {
        std::lock_guard lock(mutex);

        return feed.binding();
    }

    bool publish(AdmissionMeasurements &m, IviCastEvidence before) {
        m.ivicast.reset();
        const auto pair = m.history.at("navigation").contains("failure")
                                  ? std::nullopt
                                  : navigation_pair(m.history);
        std::lock_guard lock(mutex);

        if (spent || display_.show || expired() || !pair || !current.request ||
            !before.same_show(current) || !current.connection || !current.link ||
            !current.generation || !current.pid || (current.event & 7) != 1 ||
            !m.history.contains("graphics_incarnations_sha256")) {
            return reject();
        }

        // Independent history, not a projection of the proposed frame header.
        const auto &x = pair->exchange;
        const auto &s = m.screen;
        const auto &inventory =
                m.history.at("graphics_incarnations_sha256").get_ref<const std::string &>();
        const auto healthy = [](const Json &link) {
            return link.at("malformed") == 0 && link.at("heartbeat_replies") > 0 &&
                   link.at("last_reply_age_ms").is_number_unsigned() &&
                   link.at("last_reply_age_ms") < 3500;
        };

        if (inventory.empty() || x.seq != current.sequence ||
            static_cast<unsigned>(x.view) != current.view ||
            m.history.at("link").at("generation") != x.ivc || !healthy(m.history.at("link")) ||
            !healthy(m.history.at("navigation").at("link_after")) || s.screen_pid == current.pid) {
            return reject();
        }

        media::NavigationKey key{s.session,
                                 m.history.at("guest_boot_id").get<std::string>(),
                                 s.qnx_boot,
                                 m.history.at("android_generation").get<std::uint64_t>(),
                                 s.qnx_generation,
                                 x.ivc,
                                 x.show,
                                 static_cast<std::uint8_t>(x.seq),
                                 x.view,
                                 x.pid,
                                 x.uid,
                                 pair->subscriber_start,
                                 x.registration,
                                 pair->surface,
                                 static_cast<unsigned>(s.screen_pid),
                                 s.screen_incarnation,
                                 s.screen_nonce};
        key.surface.channel = std::string(admission_geometry_channel);

        CastRoundTrip observed;

        if (!stream_matches(m, key, before, observed)) {
            return reject();
        }

        if (feed.binding()) {
            if (last != key || source != m.instance || inventory != owners) {
                return reject();
            }
        } else if (last && (versioned ? accepted.link == current.link &&
                                                accepted.connection == current.connection
                                      : last->ivc == key.ivc)) {
            // STOP retires a show, not the service that owns this TCP connection.
            if (source != m.instance || last->android_generation != key.android_generation ||
                last->android_boot != key.android_boot || last->show >= key.show) {
                return reject();
            }
        }

        m.ivicast = key;

        if (!feed.update(m)) {
            spent = true;

            return false;
        }

        const auto parsed = media::navigation_reply(m.first.bytes);

        if (!parsed) {
            return reject();
        }

        expires = m.first.start + admission_max_age -
                  std::chrono::nanoseconds(parsed->fields[16] - parsed->fields[15]);

        if (expired()) {
            return reject();
        }

        if (versioned && last && source != m.instance) {
            retired.insert(source);
        }

        accepted = current;
        proved = versioned;
        accepted.trip = observed;
        pending.reset();
        owners = inventory;
        source = m.instance;
        last = std::move(key);

        return true;
    }
};

// Production cycle shared with the host transport regression. The caller holds
// the lifecycle fence; the relay may still retire the evidence at any instant.
template <class Transport, class Lease, class Epoch, class Owned, class Run, class Mark>
std::string navigation_cycle(LiveNavigation &feed, AdmissionMeasurements &measure,
                             IviCastEvidence cast, Transport &transport, const Lease &lease,
                             const CanGuestIdentity &identity, int navigation_pull_timeout_ms,
                             const Json &epoch, Epoch navigation_epoch, Owned owned, Run adb,
                             Mark mark, std::string &phase) {
    measure.first = {};
    measure.ivicast.reset();

    if (!cast.request || !feed.snapshot().same_show(cast)) {
        return "revoked.inactive";
    }

    std::chrono::nanoseconds guest_age{};
    auto left_for_frame = [&](int left) {
        if (measure.first.bytes.empty()) {
            return left;
        }

        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
                measure.first.start + admission_max_age - guest_age - media::ReadClock::now());

        if (remaining.count() <= 0) {
            throw VoyemuError("NAVIGATION_EXPIRED", "post-read fence missed freshness budget");
        }

        return std::min(left, static_cast<int>(remaining.count()));
    };
    measure.history = navigation_history(
            identity, navigation_pull_timeout_ms,
            [&](const auto &args, int left) {
                if (!transport.current(lease)) {
                    throw VoyemuError("CAN_STALE", "navigation device replaced");
                }

                if (!feed.snapshot().same_show(cast)) {
                    throw VoyemuError("CAN_STALE", "IVICAST revoked");
                }

                const auto budget = left_for_frame(left);
                const auto started = media::ReadClock::now();
                auto result = adb(args, budget);
                mark(args[0] == "emu"                      ? "avd"
                     : args[1].starts_with("content call") ? "provider.sf"
                     : args[1].starts_with("set -o")       ? "wm.dm.owner"
                     : args[1] == "cat"                    ? "boot"
                                                           : "token",
                     started);

                if (result.timed_out && budget < left) {
                    throw VoyemuError("NAVIGATION_EXPIRED", "post-read fence timed out");
                }

                return result;
            },
            epoch, navigation_epoch,
            [&](int left) {
                phase = "channel";
                measure.first.start = media::ReadClock::now();
                // A slow read cannot buy freshness or consume the entire probe
                // deadline.
                auto reply = NavigationFrameChannel::read(
                        transport, lease,
                        std::min(left, static_cast<int>(admission_max_age.count())),
                        media::maximum_message);
                measure.first.read = media::ReadClock::now();
                mark("frame", measure.first.start);

                if (reply.exit_code || reply.timed_out) {
                    throw VoyemuError("CAN_TRANSPORT_UNKNOWN", "navigation pipe interrupted");
                }

                const auto parsed = media::navigation_reply(reply.output);

                if (!parsed) {
                    throw VoyemuError(reply.output.empty() ? "NAVIGATION_EMPTY"
                                                           : "NAVIGATION_INVALID",
                                      "incomplete frame");
                }

                if (!admission_fresh(measure.first, *parsed, measure.first.read)) {
                    throw VoyemuError("NAVIGATION_EXPIRED",
                                      "guest and read exceeded freshness budget");
                }

                guest_age = std::chrono::nanoseconds(parsed->fields[16] - parsed->fields[15]);
                mark("guest.residence", media::ReadClock::now() - guest_age);
                measure.first.bytes = std::move(reply.output);
                phase = "observation.after";
            });

    if (!owned() || !transport.current(lease) || epoch != navigation_epoch()) {
        return "revoked.epoch";
    }

    const auto &evidence = measure.history.at("navigation");

    if (evidence.contains("failure")) {
        return evidence.at("failure").get<std::string>();
    }

    const auto reply = media::navigation_reply(measure.first.bytes);

    if (!reply || !admission_fresh(measure.first, *reply, media::ReadClock::now())) {
        return "freshness.expired";
    }

    measure.instance = measure.history.at("source_instance").get<std::string>();
    mark("frame.fenced", measure.first.start);
    const bool published = feed.publish(measure, cast);
    mark("frame.publish", measure.first.start);

    if (!published) {
        // Neither the Screen claim nor an IPK submission measures IVICAST.
        return !measure.ivicast ? "observation.ivicast_unmeasured" : "revoked.binding";
    }

    return {};
}
} // namespace voyemu

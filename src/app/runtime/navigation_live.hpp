#pragma once
#include "ivicast.hpp"
#include "navigation_admission.hpp"
#include <mutex>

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
    media::ReadClock::time_point renewed{}, expires{};
    NavigationGeneration feed;

    bool expired() const {
        const auto now = media::ReadClock::now();

        return now - renewed >= admission_max_age || (feed.binding() && now >= expires);
    }

    bool reject() {
        spent = spent || feed.binding().has_value();
        feed.revoke();

        return false;
    }

public:
    const std::filesystem::path &backing() const {
        return feed.backing;
    }

    LiveNavigation(std::filesystem::path path, std::string session, std::uint64_t generation)
        : feed(std::move(path), std::move(session), generation) {}

    void observe(IviCastEvidence next) {
        std::lock_guard lock(mutex);

        if (current == next && current.request && expired()) {
            spent = true;
            reject();
        }

        renewed = media::ReadClock::now();

        if (current == next) {
            return;
        }

        reject();
        current = next;
        spent = !next.request || next.request <= request;
        request = std::max(request, next.request);
    }

    IviCastEvidence snapshot() {
        std::lock_guard lock(mutex);

        if (current.request && expired()) {
            spent = true;
            reject();
        }

        return spent ? IviCastEvidence{} : current;
    }

    bool revoke() {
        std::lock_guard lock(mutex);
        const bool active = feed.binding().has_value();

        reject();

        return active;
    }

    void close() {
        std::lock_guard lock(mutex);

        current = {};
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

        if (spent || expired() || !pair || !current.request || before != current ||
            !current.connection || !current.link || !current.generation || !current.pid ||
            (current.event & 7) != 1 || !m.history.contains("graphics_incarnations_sha256")) {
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
            m.history.at("link").at("generation") != x.ivc || x.ivc != current.connection ||
            !healthy(m.history.at("link")) ||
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

        if (feed.binding()) {
            if (last != key || source != m.instance || inventory != owners) {
                return reject();
            }
        } else if (last && last->android_generation == key.android_generation &&
                   source == m.instance && last->ivc == key.ivc && last->show >= key.show) {
            return reject();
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

    if (!cast.request || feed.snapshot() != cast) {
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

                if (feed.snapshot() != cast) {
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

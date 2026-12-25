#pragma once
#include "../graphics/navigation_transport.hpp"
#include "can_observation.hpp"
#include "navigation_observation.hpp"
#include "navigation_source.hpp"
#include "process.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace voyemu {
// The private admission of one measured show. The projection history alone
// proves nothing about pixels: only a live U + Q measurement of the Surface,
// the receiver, the region and the Screen alpha may admit a binding. Absent,
// unverified, incomplete or foreign records keep the whole path off.
struct NavigationAdmission {
    media::NavigationBinding binding;
    std::string instance; // source_instance of the admitted CanBus history
    std::string u, q;     // live measurement evidence identifiers

    static std::optional<NavigationAdmission> parse(const Json &record) {
        try {
            if (!record.is_object() || record.at("schema") != 1 || record.at("verified") != true ||
                !record.contains("binding") || !record.at("binding").is_object()) {
                return {};
            }

            NavigationAdmission admitted;
            admitted.instance = record.at("instance").get<std::string>();
            admitted.u = record.at("u").get<std::string>();
            admitted.q = record.at("q").get<std::string>();
            const auto &b = record.at("binding");

            if (admitted.instance.empty() || admitted.u.empty() || admitted.q.empty()) {
                return {};
            }

            const auto &k = b.at("key");
            const auto &s = k.at("surface");
            const auto text = [](const Json &value) {
                return value.get_ref<const std::string &>();
            };
            const auto number = [](const Json &value) {
                return value.get<std::uint64_t>();
            };
            media::NavigationBinding &binding = admitted.binding;
            binding.key.session = text(k.at("session"));
            binding.key.android_boot = text(k.at("android_boot"));
            binding.key.qnx_boot = text(k.at("qnx_boot"));
            binding.key.android_generation = number(k.at("android_generation"));
            binding.key.qnx_generation = number(k.at("qnx_generation"));
            binding.key.ivc = number(k.at("ivc"));
            binding.key.show = number(k.at("show"));
            binding.key.seq8 = static_cast<std::uint8_t>(number(k.at("seq8")));
            const auto view = text(k.at("view"));

            if (view == "small") {
                binding.key.view = media::NavigationView::small;
            } else if (view == "full") {
                binding.key.view = media::NavigationView::full;
            } else {
                return {};
            }

            binding.key.subscriber_pid = static_cast<unsigned>(number(k.at("subscriber_pid")));
            binding.key.subscriber_uid = static_cast<unsigned>(number(k.at("subscriber_uid")));
            binding.key.subscriber_start = number(k.at("subscriber_start"));
            binding.key.registration = number(k.at("registration"));
            binding.key.screen_pid = static_cast<unsigned>(number(k.at("screen_pid")));
            binding.key.screen_incarnation = number(k.at("screen_incarnation"));
            binding.key.screen_nonce = text(k.at("screen_nonce"));
            binding.key.surface.activity = text(s.at("activity"));
            binding.key.surface.window = text(s.at("window"));
            binding.key.surface.layer = text(s.at("layer"));
            binding.key.surface.channel = text(s.at("channel"));
            binding.key.surface.owner_pid = static_cast<unsigned>(number(s.at("owner_pid")));
            binding.key.surface.owner_uid = static_cast<unsigned>(number(s.at("owner_uid")));
            binding.key.surface.logical_display =
                    static_cast<unsigned>(number(s.at("logical_display")));
            binding.key.surface.owner_start = number(s.at("owner_start"));
            const auto &g = b.at("geometry");
            binding.geometry.width = static_cast<unsigned>(number(g.at("width")));
            binding.geometry.height = static_cast<unsigned>(number(g.at("height")));
            binding.geometry.stride_bytes = static_cast<unsigned>(number(g.at("stride_bytes")));
            binding.geometry.rotation_degrees =
                    static_cast<unsigned>(number(g.at("rotation_degrees")));
            const auto format = text(g.at("format"));

            if (format == "rgba8888") {
                binding.geometry.format = media::PixelLayout::rgba8888;
            } else if (format == "bgra8888") {
                binding.geometry.format = media::PixelLayout::bgra8888;
            } else {
                return {};
            }

            const auto &r = b.at("region");
            binding.region.x = static_cast<unsigned>(number(r.at("x")));
            binding.region.y = static_cast<unsigned>(number(r.at("y")));
            binding.region.width = static_cast<unsigned>(number(r.at("width")));
            binding.region.height = static_cast<unsigned>(number(r.at("height")));
            const auto alpha = text(r.at("alpha"));

            if (alpha == "straight") {
                binding.region.alpha = media::ScreenAlpha::straight;
            } else if (alpha == "premultiplied") {
                binding.region.alpha = media::ScreenAlpha::premultiplied;
            } else {
                return {};
            }

            binding.producer_clock = text(b.at("producer_clock"));
            binding.producer_floor_ns = number(b.at("producer_floor_ns"));
            binding.opened = media::ReadClock::time_point(
                    std::chrono::nanoseconds(number(b.at("opened_ns"))));
            binding.max_age = std::chrono::nanoseconds(number(b.at("max_age_ns")));
            const auto &attachment = b.at("attachment");
            binding.attachment.observation = number(attachment.at("observation"));
            binding.attachment.event = number(attachment.at("event"));
            const auto &receipt = b.at("receipt");
            binding.receipt.publication = number(receipt.at("publication"));
            binding.receipt.submitted = receipt.at("submitted") == true;
            binding.nav = b.at("nav") == true;
            binding.ivicast = b.at("ivicast") == true;
            binding.verified_screen_alpha = b.at("verified_screen_alpha") == true;
            binding.isolated_instrument_surface = b.at("isolated_instrument_surface") == true;
            binding.attachment.key = binding.key;
            binding.receipt.key = binding.key;
            binding.receipt.observation = binding.attachment.observation;
            binding.receipt.surface_event = binding.attachment.event;
            // The binding is only complete when the stock source rules accept it;
            // the same rules later gate every republished record.
            media::NavigationSource validator;

            if (!validator.bind(binding)) {
                return {};
            }

            return admitted;
        } catch (const Json::exception &) {
            return {};
        } catch (const VoyemuError &) {
            return {};
        }
    }

    // Read the private session record. A missing record is the normal state.
    static std::optional<NavigationAdmission> load(const std::filesystem::path &record) {
        std::error_code absent;

        if (!std::filesystem::exists(record, absent) || absent ||
            std::filesystem::is_symlink(record)) {
            return {};
        }

        const auto size = std::filesystem::file_size(record);

        if (size == 0 || size > 16384) {
            return {};
        }

        std::ifstream file(record, std::ios::binary);
        std::string text(size, '\0');

        if (!file.read(text.data(), static_cast<std::streamsize>(size))) {
            return {};
        }

        return parse(Json::parse(text));
    }
};

// The stock host side of one show over the transport: pull the measured CanBus
// binding, publish the binding with every fresh frame, revoke on any loss of
// the owner lease or identity. One producer per CanBus incarnation.
class NavigationTransmitter {
public:
    explicit NavigationTransmitter(std::filesystem::path backing, std::string instance)
        : owned_writer_(std::make_unique<navi::Writer>(std::move(backing))),
          writer_(*owned_writer_), pull_(source_), instance_(std::move(instance)) {}

    NavigationTransmitter(navi::Writer &writer, std::string instance)
        : writer_(writer), pull_(source_), instance_(std::move(instance)) {}

    // One bounded step. `state` returns the live CanBus history with its
    // measured binding, or nothing when the owner lease no longer holds; the
    // channel carries the private frame stream and fences the lease itself.
    template <class Channel, class Lease, class State>
    bool pull(Channel &channel, const Lease &lease, State state, int timeout_ms) {
        bool submitted = false;

        try {
            submitted = pull_navigation(pull_, channel, lease, instance_, state, timeout_ms);
        } catch (...) {
            retire();
            throw;
        }

        return publish(submitted);
    }

    bool deliver(const media::NavigationBinding &binding, std::string_view bytes,
                 media::ReadClock::time_point start, media::ReadClock::time_point read) {
        return publish(pull_.accept(binding, bytes, start, read));
    }

    bool active() const {
        return pull_.active().has_value();
    }

private:
    bool publish(bool submitted) {
        const auto sample = source_.receiver_sample();

        if (submitted && pull_.active() && sample) {
            if (auto frame = source_.latest(pull_.active()->key, sample, media::ReadClock::now())) {
                writer_.publish(*pull_.active(), *frame, sample);
                published_ = true;

                return true;
            }
        }

        if (published_ && (!pull_.active() || !source_.bound() || !sample)) {
            retire();
        }

        return false;
    }

public:
    // Retire the published show for every reader; loss of the owner, a closed
    // channel and a session close all pass through here.
    void retire() {
        pull_.clear();

        if (std::exchange(published_, false)) {
            writer_.revoke();
        }
    }

private:
    std::unique_ptr<navi::Writer> owned_writer_;
    navi::Writer &writer_;
    media::NavigationSource source_;
    media::NavigationPull pull_;
    std::string instance_;
    bool published_ = false;
};

// The admitted stock frame channel of one CanBus incarnation. No host read of
// the private frames exists by default: the lease is the same fence the CAN
// observation uses, and the reader is the measured live capability of the
// guest receiver. A closed reader keeps the whole path revoked, never stale.
class NavigationFrameChannel {
public:
    using Lease = std::uint64_t;
    using Fence = std::function<bool(Lease)>;
    using Read = std::function<ProcessResult(int, std::size_t, Lease)>;

    // Shell v2 raw preserves RGBA, including embedded NULs, and keeps diagnostics separate.
    // Cap the whole reply independently of the embedded transport's pending byte limit.
    template <class Transport, class Device>
    static ProcessResult read(Transport &transport, const Device &lease, int timeout,
                              std::size_t maximum, const media::NavigationGeometry &geometry = {}) {
        const std::size_t pixels = geometry.height
                                           ? std::size_t(geometry.stride_bytes) * geometry.height
                                           : media::maximum_pixel_bytes;
        const auto limit = std::min(maximum,
                                    std::min<std::size_t>(pixels, media::maximum_pixel_bytes) +
                                            media::navigation_header_limit + 1);

        if (timeout <= 0 || !transport.current(lease)) {
            return {1, {}};
        }

        const auto deadline = media::ReadClock::now() + std::chrono::milliseconds(timeout);
        auto stream = transport.open_shell(
                {"shell", "content read --uri content://com.voyemu.output.vehicle/navigation"},
                timeout,
                std::min<std::size_t>(
                        limit, std::clamp<std::size_t>(pixels, 1024 * 1024, 6 * 1024 * 1024)),
                lease, true);
        stream.close_stdin();
        std::string bytes;
        bytes.reserve(
                std::min<std::size_t>(limit, 1920 * 720 * 4 + media::navigation_header_limit));

        while (media::ReadClock::now() < deadline && transport.current(lease)) {
            auto chunk = stream.poll();

            if (!chunk.error_output.empty() || chunk.output.size() > limit - bytes.size()) {
                return {1, {}};
            }

            bytes += chunk.output;

            if (chunk.terminal) {
                if (chunk.status || chunk.terminal->exit_code || chunk.terminal->timed_out ||
                    !transport.current(lease) || media::ReadClock::now() >= deadline) {
                    return {1, {}};
                }

                return {0, std::move(bytes)};
            }

            if (chunk.output.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }

        return {1, {}, true};
    }

    NavigationFrameChannel(Fence current, Read read_frame)
        : current_(std::move(current)), read_(std::move(read_frame)) {}

    bool current(Lease lease) const {
        return current_(lease);
    }

    ProcessResult read_frame(int timeout_ms, std::size_t maximum, Lease lease) {
        return read_(timeout_ms, maximum, lease);
    }

private:
    Fence current_;
    Read read_;
};
} // namespace voyemu

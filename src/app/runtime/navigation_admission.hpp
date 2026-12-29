#pragma once
#include "navigation_ipc.hpp"
#include "navigation_observation.hpp"
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace voyemu {
// Automatic admission of one measured show. Breaks the historic cycle (a pull
// required an admission file that nothing could produce) by deriving the
// record from live measurements only: the Contiguous CanBus exchange, the
// independent window/layer/display probes, the first and later frame headers
// and pixels of the private receiver channel. No flag of this record is set by
// hand: every boolean is the outcome of a positive check on measured bytes.
inline constexpr std::string_view admission_geometry_channel = "Cluster-Navi-Display/ImageReader";

// One measured frame reply of the private navigation channel: the complete
// bytes of `content read` (ASCII header, then packed RGBA rows).
struct AdmissionFrame {
    std::string bytes;
    media::ReadClock::time_point start{}, read{};
};

// The screen alpha of a measured show is verified from the bytes themselves:
// every pixel of the isolated receiver buffer must be fully opaque. With a
// uniform 255 channel the straight/premultiplied composition equations agree,
// so the convention carries no guessed blend and nothing is hand-set.
inline bool admission_uniform_opaque(std::string_view pixels) {
    if (pixels.size() % 4) {
        return false;
    }

    for (std::size_t at = 3; at < pixels.size(); at += 4) {
        if (static_cast<unsigned char>(pixels[at]) != 0xff) {
            return false;
        }
    }

    return !pixels.empty();
}

// Never extend freshness because a pipe was slow. Charge guest residence and
// the entire host transfer, including post-read fences, against the old floor.
inline constexpr auto admission_max_age = std::chrono::milliseconds(250);

inline bool admission_fresh(const AdmissionFrame &frame, const media::NavigationReply &reply,
                            media::ReadClock::time_point now) {
    if (frame.start > frame.read || frame.read > now || now - frame.start >= admission_max_age) {
        return false;
    }

    const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(admission_max_age -
                                                                           (now - frame.start));

    return reply.fields[16] - reply.fields[15] < static_cast<std::uint64_t>(left.count());
}

inline std::string admission_view(media::NavigationView view) {
    return view == media::NavigationView::small ? "small" : "full";
}

inline std::string admission_alpha(media::ScreenAlpha alpha) {
    return alpha == media::ScreenAlpha::straight ? "straight" : "premultiplied";
}

// Serialization counterpart of NavigationAdmission::parse; the loaded form of
// this record must stay byte-identical through parse().
inline Json navigation_admission_json(const media::NavigationBinding &binding,
                                      std::string_view instance, std::string_view u,
                                      std::string_view q) {
    const auto &k = binding.key;
    const auto &s = k.surface;
    const auto &g = binding.geometry;
    const auto &r = binding.region;
    const auto opened =
            std::chrono::duration_cast<std::chrono::nanoseconds>(binding.opened.time_since_epoch())
                    .count();
    Json key;

    key["session"] = k.session;
    key["android_boot"] = k.android_boot;
    key["qnx_boot"] = k.qnx_boot;
    key["android_generation"] = k.android_generation;
    key["qnx_generation"] = k.qnx_generation;
    key["ivc"] = k.ivc;
    key["show"] = k.show;
    key["seq8"] = k.seq8;
    key["view"] = admission_view(k.view);
    key["subscriber_pid"] = k.subscriber_pid;
    key["subscriber_uid"] = k.subscriber_uid;
    key["subscriber_start"] = k.subscriber_start;
    key["registration"] = k.registration;
    key["screen_pid"] = k.screen_pid;
    key["screen_incarnation"] = k.screen_incarnation;
    key["screen_nonce"] = k.screen_nonce;
    Json surface;
    surface["activity"] = s.activity;
    surface["window"] = s.window;
    surface["layer"] = s.layer;
    surface["channel"] = s.channel;
    surface["owner_pid"] = s.owner_pid;
    surface["owner_uid"] = s.owner_uid;
    surface["logical_display"] = s.logical_display;
    surface["owner_start"] = s.owner_start;
    key["surface"] = surface;
    Json geometry;
    geometry["width"] = g.width;
    geometry["height"] = g.height;
    geometry["stride_bytes"] = g.stride_bytes;
    geometry["rotation_degrees"] = g.rotation_degrees;
    geometry["format"] = g.format == media::PixelLayout::rgba8888 ? "rgba8888" : "bgra8888";
    Json region;
    region["x"] = r.x;
    region["y"] = r.y;
    region["width"] = r.width;
    region["height"] = r.height;
    region["alpha"] = admission_alpha(r.alpha);
    Json attachment;
    attachment["observation"] = binding.attachment.observation;
    attachment["event"] = binding.attachment.event;
    Json receipt;
    receipt["publication"] = binding.receipt.publication;
    receipt["submitted"] = binding.receipt.submitted;
    Json body;
    body["key"] = key;
    body["geometry"] = geometry;
    body["region"] = region;
    body["producer_clock"] = binding.producer_clock;
    body["producer_floor_ns"] = binding.producer_floor_ns;
    body["opened_ns"] = opened;
    body["max_age_ns"] = binding.max_age.count();
    body["attachment"] = attachment;
    body["receipt"] = receipt;
    body["nav"] = binding.nav;
    body["ivicast"] = binding.ivicast;
    body["verified_screen_alpha"] = binding.verified_screen_alpha;
    body["isolated_instrument_surface"] = binding.isolated_instrument_surface;
    Json record;
    record["schema"] = 1;
    record["verified"] = true;
    record["instance"] = instance;
    record["u"] = u;
    record["q"] = q;
    record["binding"] = body;

    return record;
}

// The identity of the live Screen producer of this cluster generation. Every
// field comes from the same worker facts the graphics backend checks.
struct AdmissionScreen {
    std::string session, qnx_boot, screen_nonce;
    std::uint64_t qnx_generation{}, screen_pid{}, screen_incarnation{};
};

// Measure the admission of one live show from the fresh CanBus history, the
// independent probes it already carries and one or two complete frame replies.
// Returns the binding the stock rules accept, or nothing on any failed check:
// a tampered row, a truncated stream, a stale session, a substituted surface
// or a cancelled/closed exchange never admits.
struct AdmissionMeasurements {
    Json history;         // navigation_history output of this step
    std::string instance; // source_instance of the same history
    AdmissionScreen screen;
    // Independent, current QNX receiver evidence. No inference from a submitted
    // Android receipt, DLT text, MCD numbers or the presence of opaque pixels.
    std::optional<media::NavigationKey> ivicast;
    AdmissionFrame first, next; // one or two replies of the private channel
};

// A public snapshot deliberately carries no attachment verdict. Only compare
// it with the identity from a complete private reply of this live generation.
inline bool revalidate_navigation(Json &history, std::string_view instance,
                                  const media::NavigationBinding &binding) {
    try {
        auto &evidence = history.at("navigation");

        if (history.at("cluster_incarnation") != binding.key.qnx_boot ||
            evidence.at("attachment_verified") != false) {
            return false;
        }

        evidence["attachment_verified"] = true;

        if (navigation_binding(history, instance, binding) != binding) {
            evidence["attachment_verified"] = false;

            return false;
        }

        return true;
    } catch (const Json::exception &) {
        return false;
    }
}

inline std::optional<media::NavigationBinding>
admission_from_measurement(const AdmissionMeasurements &measure) try {
    const auto &history = measure.history;

    if (!history.contains("navigation") ||
        history.at("navigation").at("attachment_verified") != false ||
        !history.contains("presentation")) {
        return {};
    }

    const auto first = media::navigation_reply(measure.first.bytes);

    if (!first || !admission_fresh(measure.first, *first, media::ReadClock::now()) ||
        !admission_uniform_opaque(first->pixels)) {
        return {};
    }

    const auto &header = *first;
    const auto view = header.fields[3];

    if (view != static_cast<std::uint64_t>(media::NavigationView::small) &&
        view != static_cast<std::uint64_t>(media::NavigationView::full)) {
        return {};
    }

    if (!measure.next.bytes.empty()) {
        const auto next = media::navigation_reply(measure.next.bytes);

        if (!next || !admission_fresh(measure.next, *next, media::ReadClock::now()) ||
            !admission_uniform_opaque(next->pixels) ||
            !std::equal(header.fields.begin(), header.fields.begin() + 14, next->fields.begin()) ||
            next->fields[14] <= header.fields[14] || next->fields[15] <= header.fields[15] ||
            next->fields[16] < header.fields[16]) {
            return {};
        }
    }

    const auto width = header.fields[11], height = header.fields[12], stride = width * 4;
    // Build the candidate binding from the header identity only. The full
    // records match below must confirm it; a header alone never admits.
    media::NavigationBinding measured;
    media::NavigationKey &key = measured.key;
    auto output = navigation_pair(history);

    if (!output) {
        return {};
    }

    key.session = measure.screen.session;
    key.android_boot = history.at("guest_boot_id").get<std::string>();
    key.qnx_boot = measure.screen.qnx_boot;
    key.android_generation = history.at("android_generation").get<std::uint64_t>();
    key.qnx_generation = measure.screen.qnx_generation;
    key.ivc = header.fields[0];
    key.show = header.fields[1];
    key.seq8 = static_cast<std::uint8_t>(header.fields[2]);
    key.view = static_cast<media::NavigationView>(view);
    key.subscriber_pid = static_cast<unsigned>(header.fields[4]);
    key.subscriber_uid = static_cast<unsigned>(header.fields[5]);
    key.registration = header.fields[6];
    key.screen_pid = static_cast<unsigned>(measure.screen.screen_pid);
    key.screen_incarnation = measure.screen.screen_incarnation;
    key.screen_nonce = measure.screen.screen_nonce;
    key.surface = output->surface;
    key.surface.channel = std::string(admission_geometry_channel);
    key.subscriber_start = output->subscriber_start;

    if (header.fields[10] != key.surface.logical_display) {
        return {};
    }

    measured.geometry = {static_cast<unsigned>(width), static_cast<unsigned>(height),
                         static_cast<unsigned>(stride), 0, media::PixelLayout::rgba8888};
    // The region is the whole measured video input of the show; no cropped or
    // hand-drawn rectangle exists at this level yet.
    measured.region = {0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height),
                       media::ScreenAlpha::straight};
    measured.producer_clock = "android.nanoTime";
    measured.producer_floor_ns = header.fields[13];

    if (!measured.producer_floor_ns) {
        return {};
    }

    if (measure.first.start > measure.first.read || measure.first.read > media::ReadClock::now()) {
        return {};
    }

    measured.opened = measure.first.start;
    measured.max_age = admission_max_age;
    measured.attachment = {measured.key, header.fields[7], header.fields[8]};
    measured.receipt = {measured.key, header.fields[7], header.fields[9], header.fields[8], true};
    measured.nav = output->exchange.show == key.show && output->exchange.ivc == key.ivc;
    measured.ivicast = measure.ivicast == key;
    measured.verified_screen_alpha = admission_uniform_opaque(first->pixels);
    measured.isolated_instrument_surface = output->surface.logical_display == header.fields[10];
    // The independent probes carried by this history: the surface was attached
    // during the recorded exchange and the frame header repeats that identity.
    // Only now may the history carry the measured attachment verdict; the
    // records checks of the stock binding remain untouched and re-run below.
    Json verified = history;
    media::NavigationSource validator;

    if (revalidate_navigation(verified, measure.instance, measured) && validator.bind(measured)) {
        return measured;
    }

    return {};
} catch (const Json::exception &) {
    return {};
}

// Workers know the generation's empty backing before the first show. Only a
// fenced, fresh measurement may populate it. An on-disk report is never input.
class NavigationGeneration {
public:
    NavigationGeneration(std::filesystem::path path, std::string session, std::uint64_t generation,
                         bool shared = false)
        : backing(std::move(path)), session_(std::move(session)), generation_(generation),
          writer_(backing, shared) {}

    navi::Import import_display(const navi::DisplayLease &lease,
                                const navi::DisplayInputs &inputs) {
        return writer_.import_display(lease, generation_, inputs);
    }

    const std::filesystem::path backing;

    const std::optional<media::NavigationBinding> &binding() const {
        return binding_;
    }

    void display(const navi::DisplayLease &lease) {
        writer_.display(lease);
        leased_ = lease.show != 0;
    }

    void revoke() {
        if (leased_) {
            display({});
        }

        binding_.reset();

        if (sender_) {
            sender_->retire();
        }
    }

    void close() {
        revoke();
        writer_.close_backing(backing);
    }

    bool update(AdmissionMeasurements &measure) {
        const auto &s = measure.screen;

        if (s.session != session_ || s.qnx_generation != generation_ || measure.instance.empty()) {
            revoke();

            return false;
        }

        if (binding_) {
            const auto &key = binding_->key;

            if (measure.ivicast != key || instance_ != measure.instance ||
                key.screen_pid != s.screen_pid || key.screen_nonce != s.screen_nonce ||
                key.screen_incarnation != s.screen_incarnation || key.qnx_boot != s.qnx_boot ||
                !revalidate_navigation(measure.history, instance_, *binding_)) {
                revoke();

                return false;
            }
        }

        const auto &frame = measure.first;
        const auto parsed = media::navigation_reply(frame.bytes);

        if (!parsed || !admission_fresh(frame, *parsed, media::ReadClock::now())) {
            revoke();

            return false;
        }

        if (!binding_) {
            binding_ = admission_from_measurement(measure);

            if (!binding_) {
                return false;
            }

            if (!sender_ || instance_ != measure.instance) {
                instance_ = measure.instance;
                sender_.emplace(writer_, instance_);
            }
        }

        if (!admission_uniform_opaque(parsed->pixels) || !sender_ ||
            !sender_->deliver(*binding_, frame.bytes, frame.start, frame.read)) {
            revoke();

            return false;
        }

        return true;
    }

private:
    const std::string session_;
    const std::uint64_t generation_;
    navi::Writer writer_;
    bool leased_{};
    std::string instance_;
    std::optional<NavigationTransmitter> sender_;
    std::optional<media::NavigationBinding> binding_;
};
} // namespace voyemu

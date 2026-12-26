#pragma once
#include "media_wire.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <limits>
#include <mutex>
#include <string>
#include <utility>

namespace voyemu::media {
// Private observation only. A Window, a SurfaceFlinger layer and an SDK channel
// are different namespaces. Never derive any one of them from another's number.
inline constexpr std::string_view instrument_activity =
        "com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity";

// Run through the existing bounded guest observation transport. Keep only the
// target window fields; the enclosing boot and PID checks belong to the caller.
inline constexpr std::string_view navigation_windows = R"sh(set -o pipefail
dumpsys window windows | { grep -E 'Window #.* Window\{|mDisplayId=|mSession=|mOwnerUid=|mHasSurface=|mSurface=|mDrawState=' || [ $? = 1 ]; } | while IFS= read -r line; do
    case "$line" in
        *'Window #'*' Window{'*' com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity}'*) target=1; printf '%s\n' "$line";;
        *'Window #'*' Window{'*) target=;;
        *mDisplayId=*|*mSession=*|*mOwnerUid=*|*mHasSurface=*|*mSurface=*|*mDrawState=*)
            if [ -n "$target" ]; then printf '%s\n' "$line"; fi;;
    esac
done
)sh";
inline constexpr std::string_view navigation_displays = R"sh(set -o pipefail
dumpsys display | grep -F 'Cluster-Navi-Display' || [ $? = 1 ]
)sh";

struct NavigationSurface {
    std::string activity, window, layer, channel;
    unsigned owner_pid{}, owner_uid{}, logical_display{};
    std::uint64_t owner_start{};
    bool operator==(const NavigationSurface &) const = default;

    bool identified() const {
        return activity == instrument_activity && !window.empty() && !layer.empty() &&
               !channel.empty() && owner_pid && owner_uid && owner_start && logical_display;
    }
};

// A single drawn Window and its layers are a candidate, not proof of its output. Never pick
// the first match during transitions. PID incarnation and channel still need independent evidence.
inline std::optional<NavigationSurface> navigation_candidate(std::string_view windows,
                                                             std::string_view layers,
                                                             std::string_view child = {}) {
    auto unique = [&](std::string_view marker) -> std::string_view {
        const auto pos = windows.find(marker);

        if (pos == windows.npos || windows.find(marker, pos + marker.size()) != windows.npos) {
            return {};
        }

        return windows.substr(pos + marker.size());
    };
    auto number = [](std::string_view value, std::string_view delimiters) -> unsigned {
        if (value.empty()) {
            return 0;
        }

        unsigned result{};
        const auto end = value.data() + value.size();
        // from_chars parses [first, last) and needs no null terminator behind the passed range.
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
        const auto parsed = std::from_chars(value.data(), end, result);

        return parsed.ec == std::errc{} && parsed.ptr != end &&
                               delimiters.find(*parsed.ptr) != delimiters.npos
                       ? result
                       : 0;
    };
    const auto window = unique(" Window{");
    const auto session = unique("mSession=Session{");
    const auto space = session.find(' ');
    const auto title = window.substr(0, window.find('\n'));

    if (!title.ends_with(std::string(" ") + std::string(instrument_activity) + "}:") ||
        space == session.npos || space >= session.find('}') || !layers.ends_with('\n')) {
        return {};
    }

    layers.remove_suffix(1);
    const auto suffix = layers.substr(std::min(layers.size(), instrument_activity.size()));

    if (!layers.starts_with(instrument_activity) || !suffix.starts_with('#') || suffix.size() < 2 ||
        suffix.find_first_not_of("0123456789", 1) != suffix.npos || !windows.ends_with('\n') ||
        !unique("mHasSurface=").starts_with("true ") ||
        !unique("mDrawState=").starts_with("HAS_DRAWN ") ||
        !unique("isReadyForDisplay()=").starts_with("true ") ||
        !unique("mLastHidden=").starts_with("false\n")) {
        return {};
    }

    const auto task = number(unique("rootTaskId="), " \n");
    auto surface = unique("mSurface=");
    const auto name = "Surface(name=" + std::string(instrument_activity) + ")/@0x";

    if (!task || !surface.starts_with(name)) {
        return {};
    }

    surface.remove_prefix(name.size());
    surface = surface.substr(0, surface.find('\n'));

    if (surface.empty() || surface.size() > 16 ||
        surface.find_first_not_of("0123456789abcdef") != surface.npos ||
        surface.find_first_not_of('0') == surface.npos) {
        return {};
    }

    NavigationSurface result;
    result.activity = instrument_activity;
    // A Window token can survive replacement of the underlying Surface.
    result.window = std::string(title) + " task=" + std::to_string(task) +
                    " surface=" + std::string(surface);
    result.layer = layers;

    if (!child.empty()) {
        if (child != "SurfaceView - " + result.layer) {
            return {};
        }

        // Keep both names in the key so losing the child revokes the observation.
        result.layer = std::string(child) + " | " + result.layer;
    }

    result.owner_pid = number(session.substr(space + 1), ":");
    result.owner_uid = number(unique("mOwnerUid="), " \n");
    result.logical_display = number(unique("mDisplayId="), " \n");

    if (!result.owner_pid || !result.owner_uid || !result.logical_display) {
        return {};
    }

    return result;
}

// SDK getScreenshot is only a probe. A successful match does not prove that
// the SDK timestamp is the producer clock or that the layer owns the channel.
struct NavigationProbe {
    NavigationSurface surface;
    GuestDisplay sdk;
    std::span<const GuestDisplay> public_screens;

    bool isolated() const {
        return surface.identified() && sdk.id && !public_screens.empty() &&
               std::none_of(public_screens.begin(), public_screens.end(), [&](auto screen) {
                   return sdk.id == screen.id;
               });
    }
};

enum class NavigationView : std::uint8_t {
    unknown = 0,
    small = 1,
    full = 4
};
// The ASCII prefix is bounded independently of the packed binary rows.
inline constexpr std::size_t navigation_header_limit = 384;
struct NavigationReply {
    std::array<std::uint64_t, 17> fields{};
    std::string_view pixels;
};

inline std::optional<NavigationReply> navigation_reply(std::string_view data) {
    const auto newline = data.substr(0, navigation_header_limit + 1).find('\n');

    if (newline == data.npos) {
        return {};
    }

    auto header = data.substr(0, newline + 1);
    NavigationReply out;

    for (auto &field : out.fields) {
        const auto end = header.data() + header.size();
        // from_chars parses [first, last) and needs no null terminator behind the passed range.
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
        const auto parsed = std::from_chars(header.data(), end, field);

        if (parsed.ec != std::errc{} || parsed.ptr == end ||
            *parsed.ptr != (&field == &out.fields.back() ? '\n' : ' ')) {
            return {};
        }

        header.remove_prefix(parsed.ptr - header.data() + 1);
    }

    const auto &f = out.fields;
    constexpr auto max_id = std::numeric_limits<unsigned>::max();
    const auto width = f[11], height = f[12];
    out.pixels = data.substr(newline + 1);

    if (f[2] > 255 || f[4] > max_id || f[5] > max_id || f[10] > max_id || !width || width > 4096 ||
        !height || height > 4096 || width > maximum_pixel_bytes / 4 / height ||
        out.pixels.size() != width * height * 4 || !f[14] || f[15] <= f[13] || f[16] < f[15]) {
        return {};
    }

    return out;
}

struct NavigationKey {
    std::string session, android_boot, qnx_boot;
    std::uint64_t android_generation{}, qnx_generation{}, ivc{}, show{};
    std::uint8_t seq8{};
    NavigationView view{};
    unsigned subscriber_pid{}, subscriber_uid{};
    std::uint64_t subscriber_start{}, registration{};
    NavigationSurface surface;
    unsigned screen_pid{};
    std::uint64_t screen_incarnation{};
    std::string screen_nonce;
    bool operator==(const NavigationKey &) const = default;
};

using ReadClock = std::chrono::steady_clock;
enum class PixelLayout {
    rgba8888,
    bgra8888
};
struct NavigationGeometry {
    unsigned width{}, height{}, stride_bytes{}, rotation_degrees{};
    PixelLayout format{};
    bool operator==(const NavigationGeometry &) const = default;
};
struct NavigationFrame {
    NavigationKey key;
    NavigationGeometry geometry;
    std::uint64_t number{}, producer_ns{};
    std::string producer_clock;
    ReadClock::time_point read;
    Bytes pixels;
};

// Two independently collected records. The receiver must associate its callback
// and Surface attachment with the exact outgoing txn5, not the next observed PID.
struct NavigationAttachment {
    NavigationKey key;
    std::uint64_t observation{}, event{};
    bool operator==(const NavigationAttachment &) const = default;
};
struct NavigationReceipt {
    NavigationKey key;
    std::uint64_t observation{}, publication{}, surface_event{};
    bool submitted{};
    bool operator==(const NavigationReceipt &) const = default;
};
// The measured QNX Screen layout of one show: a trusted integrator input, never
// derived from an Android number. A region without its alpha proof is inert.
enum class ScreenAlpha : std::uint8_t {
    unknown = 0,
    straight = 1,
    premultiplied = 2
};
struct NavigationRegion {
    unsigned x{}, y{}, width{}, height{};
    ScreenAlpha alpha{};
    bool operator==(const NavigationRegion &) const = default;
};
struct NavigationBinding {
    NavigationKey key;
    NavigationGeometry geometry;
    NavigationRegion region;
    std::string producer_clock;
    std::uint64_t producer_floor_ns{};
    ReadClock::time_point opened;
    std::chrono::nanoseconds max_age{};
    NavigationAttachment attachment;
    NavigationReceipt receipt;
    bool nav{}, ivicast{}, verified_screen_alpha{}, isolated_instrument_surface{};
    bool operator==(const NavigationBinding &) const = default;
};

class NavigationSource {
public:
    bool bind(NavigationBinding binding) {
        std::lock_guard lock(mutex_);

        reset();
        const auto &k = binding.key;
        const auto &s = k.surface;
        const auto &g = binding.geometry;
        const auto &attachment = binding.attachment;
        const auto &receipt = binding.receipt;

        if (attachment.key != k || receipt.key != k || !receipt.submitted || !receipt.publication ||
            !attachment.observation || attachment.observation != receipt.observation ||
            attachment.event <= last_event_ || k.show <= last_show_ ||
            receipt.publication <= last_publication_ || receipt.observation <= last_observation_ ||
            receipt.surface_event != attachment.event || !binding.nav || !binding.ivicast ||
            k.session.empty() || k.android_boot.empty() || k.qnx_boot.empty() ||
            !k.android_generation || !k.qnx_generation || !k.ivc || !k.show ||
            (k.view != NavigationView::small && k.view != NavigationView::full) ||
            !k.subscriber_pid || !k.subscriber_uid || !k.subscriber_start || !k.registration ||
            !s.identified() || !k.screen_pid || !k.screen_incarnation || k.screen_nonce.empty() ||
            !g.width || !g.height || g.width > 4096 || g.height > 4096 ||
            g.stride_bytes < g.width * 4 || g.stride_bytes % 4 ||
            g.stride_bytes > maximum_pixel_bytes / g.height ||
            (g.format != PixelLayout::rgba8888 && g.format != PixelLayout::bgra8888) ||
            g.rotation_degrees >= 360 || g.rotation_degrees % 90 ||
            binding.producer_clock.empty() || !binding.producer_floor_ns ||
            binding.max_age.count() <= 0 || !binding.verified_screen_alpha ||
            !binding.isolated_instrument_surface ||
            (binding.region.alpha != ScreenAlpha::straight &&
             binding.region.alpha != ScreenAlpha::premultiplied)) {
            return false;
        }

        const bool region_swap = g.rotation_degrees == 90 || g.rotation_degrees == 270;

        if (!binding.region.width || !binding.region.height || binding.region.width > 1920 ||
            binding.region.height > 720 || binding.region.x > 1920 - binding.region.width ||
            binding.region.y > 720 - binding.region.height ||
            binding.region.width != (region_swap ? g.height : g.width) ||
            binding.region.height != (region_swap ? g.width : g.height)) {
            return false;
        }

        last_event_ = attachment.event;
        last_show_ = k.show;
        last_observation_ = receipt.observation;
        last_publication_ = receipt.publication;
        binding_ = std::move(binding);

        return true;
    }

    // Producer 'now' must be sampled in the same clock as the buffer timestamp.
    // Reading a cached SDK reply again must not extend either deadline.
    bool offer(NavigationFrame frame, std::uint64_t producer_now_ns, ReadClock::time_point now) {
        std::lock_guard lock(mutex_);

        if (!binding_ || frame.key != binding_->key) {
            return false;
        }

        const auto &b = *binding_;

        if (frame.geometry != b.geometry || frame.producer_clock != b.producer_clock ||
            frame.pixels.size() !=
                    static_cast<std::size_t>(b.geometry.stride_bytes) * b.geometry.height) {
            reset();

            return false;
        }

        if (!frame.number || frame.producer_ns <= b.producer_floor_ns || frame.read < b.opened ||
            (frame_ && (frame.number <= frame_->number ||
                        frame.producer_ns <= frame_->producer_ns || frame.read < frame_->read)) ||
            !fresh(b, frame, producer_now_ns, now)) {
            return false;
        }

        // A reply may have been in flight during a newer receiver sample.
        receiver_floor_ = std::max(receiver_floor_, producer_now_ns);
        frame_ = std::move(frame);

        return true;
    }

    // Return an owned snapshot, never a reference into mutable producer storage.
    std::optional<NavigationFrame> latest(const NavigationKey &key, std::uint64_t producer_now_ns,
                                          ReadClock::time_point now) {
        std::lock_guard lock(mutex_);

        if (!frame_ || frame_->key != key) {
            return {};
        }

        if (!current_sample(producer_now_ns, now)) {
            return {};
        }

        return frame_;
    }

    // Receiver only. Serialize the final handoff with offer, clear and rebind.
    // The visitor must not call back into the source or wait for guest RPC.
    template <class Sample, class Visit>
    bool with_current(const NavigationKey &key, const Sample &producer_now_ns, Visit visit) {
        std::lock_guard lock(mutex_);

        if (!frame_ || frame_->key != key) {
            return false;
        }

        std::uint64_t sample{};
        try {
            sample = producer_now_ns(frame_->producer_clock);
        } catch (...) {
            reset();

            return false;
        }

        // Hold the guarded frame across current_sample: a rejected sample never
        // reaches the visitor, and current_sample keeps frame_ and binding_.
        const NavigationFrame &frame = *frame_;

        return current_sample(sample, ReadClock::now()) && visit(frame);
    }

    void clear() {
        std::lock_guard lock(mutex_);

        reset();
    }

    // Producer publication state. The transport reads these only after its own
    // fence; a false bound() always retires the transfer, never renews it.
    bool bound() const {
        std::lock_guard lock(mutex_);

        return binding_.has_value();
    }

    // The producer clock sample of the last accepted frame or check, zero before
    // the first offer. A stale sample never extends a deadline by itself.
    std::uint64_t receiver_sample() const {
        std::lock_guard lock(mutex_);

        return receiver_floor_;
    }

private:
    bool fresh(const NavigationBinding &binding, const NavigationFrame &frame,
               std::uint64_t producer_now_ns, ReadClock::time_point now) const {
        return now >= frame.read && now - frame.read <= binding.max_age &&
               producer_now_ns >= frame.producer_ns &&
               producer_now_ns - frame.producer_ns <=
                       static_cast<std::uint64_t>(binding.max_age.count());
    }

    std::uint64_t receiver_floor_{};

    bool current_sample(std::uint64_t sample, ReadClock::time_point now) {
        if (!frame_ || !binding_ || sample < receiver_floor_ ||
            !fresh(*binding_, *frame_, sample, now)) {
            reset(); // Retire this show even if the clock subsequently catches up.

            return false;
        }

        receiver_floor_ = sample;

        return true;
    }

    void reset() {
        receiver_floor_ = 0;
        frame_.reset();
        binding_.reset();
    }

    // One instance per CanBus incarnation. Closing a show retires its evidence.
    std::uint64_t last_event_{}, last_show_{}, last_observation_{}, last_publication_{};
    mutable std::mutex mutex_;
    std::optional<NavigationBinding> binding_;
    std::optional<NavigationFrame> frame_;
};
// Single producer per CanBus incarnation. The consumer keeps using
// NavigationSource under its Screen/IVICAST fence. Never run a guest
// read on the graphics thread.
class NavigationPull {
public:
    explicit NavigationPull(NavigationSource &source) : source_(source) {}

    // The measured binding of the active show, or empty when the pull retired it.
    const std::optional<NavigationBinding> &active() const {
        return active_;
    }

    void clear() {
        active_.reset();
        source_.clear();
    }

    // Observe must return a live, independently correlated Window, local
    // subscriber, submission and Screen binding, not a reconstruction from the
    // pixel header.
    template <class Channel, class Lease, class Observe>
    bool update(Channel &channel, const Lease &lease, Observe observe, int timeout_ms) {
        try {
            const auto before = observe();

            if (!before) {
                clear();

                return false;
            }

            if (!before->nav || !before->ivicast) {
                clear();

                return false;
            }

            if (!channel.current(lease)) {
                clear();

                return false;
            }

            if (timeout_ms <= 0) {
                clear();

                return false;
            }

            const auto start = ReadClock::now();
            auto reply = channel.read_frame(timeout_ms, maximum_message, lease);
            const auto read = ReadClock::now();

            if (reply.timed_out) {
                clear();

                return false;
            }

            if (reply.exit_code) {
                clear();

                return false;
            }

            if (observe() != before) {
                clear();

                return false;
            }

            if (!channel.current(lease)) {
                clear();

                return false;
            }

            return accept(*before, reply.output, start, read);
        } catch (...) {
            clear();
            throw;
        }
    }

    // A measured first image is already consumed on Android. Publish those exact
    // bytes with their original timestamps, never open a second pipe to replay it.
    bool accept(const NavigationBinding &binding, std::string_view data,
                ReadClock::time_point start, ReadClock::time_point read) {
        if (active_ != binding) {
            clear();

            if (!source_.bind(binding)) {
                return false;
            }

            active_ = binding;
        }

        if (data.empty()) {
            return false; // A hold is not another publication.
        }

        if (start > read || !submit(*active_, data, start, read)) {
            clear();

            return false;
        }

        return true;
    }

private:
    bool submit(const NavigationBinding &b, std::string_view data, ReadClock::time_point start,
                ReadClock::time_point read) {
        const auto &k = b.key;
        const auto &g = b.geometry;

        // The private receiver packs complete RGBA rows and rejects rotated
        // displays. Its channel is the actual per-show ImageReader, not an SDK
        // display ID.
        if (k.surface.channel != "Cluster-Navi-Display/ImageReader") {
            return false;
        }

        if (g.format != PixelLayout::rgba8888) {
            return false;
        }

        if (g.rotation_degrees) {
            return false;
        }

        if (g.stride_bytes != g.width * 4) {
            return false;
        }

        if (b.producer_clock != "android.nanoTime") {
            return false;
        }

        const auto reply = navigation_reply(data);

        if (!reply) {
            return false;
        }

        const auto &fields = reply->fields;
        data = reply->pixels;
        const std::uint64_t expected[]{k.ivc,
                                       k.show,
                                       k.seq8,
                                       static_cast<unsigned>(k.view),
                                       k.subscriber_pid,
                                       k.subscriber_uid,
                                       k.registration,
                                       b.attachment.observation,
                                       b.attachment.event,
                                       b.receipt.publication,
                                       k.surface.logical_display,
                                       g.width,
                                       g.height,
                                       b.producer_floor_ns};

        if (!std::equal(std::begin(expected), std::end(expected), fields.begin())) {
            return false;
        }

        if (data.size() != static_cast<std::size_t>(g.stride_bytes) * g.height) {
            return false;
        }

        if (fields[16] < fields[15]) {
            return false;
        }

        // Conservatively charge the entire transport and fence time. The host read
        // timestamp is not an Android timestamp and is never used as one.
        const auto now = ReadClock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - start);

        if (elapsed > b.max_age) {
            return false;
        }

        if (fields[16] - fields[15] > static_cast<std::uint64_t>((b.max_age - elapsed).count())) {
            return false;
        }

        return source_.offer({k, g, fields[14], fields[15], b.producer_clock, read,
                              Bytes(data.begin(), data.end())},
                             fields[16], now);
    }

    NavigationSource &source_;
    std::optional<NavigationBinding> active_;
};
} // namespace voyemu::media

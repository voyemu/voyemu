#include "navigation_transport.hpp"
#include "error.hpp"
#include "os/file_view.hpp"
#include "os/fs.hpp"
#include <array>
#include <atomic>
#include <charconv>
#include <cstring>
#include <mutex>
#include <random>
#include <stdexcept>

namespace voyemu::navi {
namespace {
constexpr std::uint64_t magic = 0x315653414E515651ULL; // "QVKNSV1"
constexpr std::uint32_t kind_frame = 1, kind_revoke = 2;

struct alignas(64) Header {
    std::uint64_t magic_value;
    std::uint32_t version, header_bytes, slot_count;
    std::uint64_t file_bytes, slot_bytes, record_bytes, pixel_bytes_low;
    std::uint32_t reserved;
    alignas(64) std::uint64_t published;
    std::uint64_t lease_stamp;
    std::uint64_t lease[6];
};
static_assert(sizeof(Header) == 128, "Navigation header ABI");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Shared transport needs lock-free 64-bit atomics");

constexpr std::size_t header_bytes = sizeof(Header);
// Version 2 is selected only for a pinned shared display. Old Screen feeds
// retain their exact record layout and extent. Plane rows travel without padding.
struct PlaneInfo {
    graphics::PlaneRoute route;
    graphics::PlaneOwner owner;
    std::uint64_t buffer, commit, sampled, expires;
    unsigned stride;
    graphics::PlaneFormat format;
    graphics::PlaneAlpha alpha;
    bool operator==(const PlaneInfo &) const = default;
};
struct alignas(64) Latch {
    std::uint64_t stamp, show, opened, count;
    std::array<PlaneInfo, 3> planes;
};
static_assert(std::is_trivially_copyable_v<Latch>);

constexpr std::size_t capacity(bool shared) {
    return shared ? 3 * frames::pixel_bytes : pixel_capacity;
}

constexpr std::size_t slot_extent(bool shared) {
    return (shared ? sizeof(Latch) : sizeof(Record)) + capacity(shared);
}

constexpr std::size_t extent(bool shared) {
    return header_bytes + slots * slot_extent(shared);
}

std::uint64_t ns(graphics::DisplayClock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}

std::uint64_t acquire(std::uint64_t &value) {
    return std::atomic_ref(value).load(std::memory_order_acquire);
}

void release(std::uint64_t &value, std::uint64_t replacement) {
    std::atomic_ref(value).store(replacement, std::memory_order_release);
}

struct Mapping {
    os::FileView view;
    std::byte *data = nullptr;

    void reset() {
        view.reset();
        data = nullptr;
    }

    Header &header() {
        return *reinterpret_cast<Header *>(data);
    }

    bool shared{};

    Latch &latch(std::uint64_t generation) {
        return *reinterpret_cast<Latch *>(data + header_bytes +
                                          (generation % slots) * slot_extent(true));
    }

    Record &record(std::uint64_t generation) {
        return *reinterpret_cast<Record *>(data + header_bytes +
                                           (generation % slots) * slot_extent(false));
    }

    std::byte *pixels(std::uint64_t generation) {
        return reinterpret_cast<std::byte *>(&record(generation)) + sizeof(Record);
    }
};

void fill(char *destination, std::size_t capacity, std::string_view value, const char *field) {
    if (value.size() + 1 > capacity) {
        throw VoyemuError("NAVIGATION_TRANSPORT",
                          std::string("binding ") + field + " does not fit the record");
    }

    std::memset(destination, 0, capacity);
    std::memcpy(destination, value.data(), value.size());
}

std::string text(const char *source, std::size_t capacity) {
    const auto end = static_cast<std::size_t>(strnlen(source, capacity));

    if (end == capacity) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "record string is not terminated");
    }

    return std::string(source, end);
}

std::uint32_t flag(std::uint32_t value, const char *field) {
    if (value > 1) {
        throw VoyemuError("NAVIGATION_TRANSPORT", std::string("record ") + field);
    }

    return value;
}

void store(Record &record, const media::NavigationBinding &binding) {
    const auto &k = binding.key;
    const auto &s = k.surface;

    record.reserved = 0;
    record.ivc = k.ivc;
    record.show = k.show;
    record.android_generation = k.android_generation;
    record.qnx_generation = k.qnx_generation;
    record.subscriber_pid = k.subscriber_pid;
    record.subscriber_uid = k.subscriber_uid;
    record.subscriber_start = k.subscriber_start;
    record.registration = k.registration;
    record.screen_pid = k.screen_pid;
    record.screen_incarnation = k.screen_incarnation;
    record.logical_display = s.logical_display;
    record.owner_pid = s.owner_pid;
    record.owner_uid = s.owner_uid;
    record.owner_start = s.owner_start;
    record.view = static_cast<std::uint32_t>(k.view);
    record.seq8 = k.seq8;
    record.observation = binding.attachment.observation;
    record.surface_event = binding.attachment.event;
    record.publication = binding.receipt.publication;
    record.submitted = binding.receipt.submitted;
    record.opened_ns = static_cast<std::uint64_t>(binding.opened.time_since_epoch().count());
    record.max_age_ns = static_cast<std::uint64_t>(binding.max_age.count());
    record.floor_ns = binding.producer_floor_ns;
    record.nav = binding.nav;
    record.ivicast = binding.ivicast;
    record.verified_screen_alpha = binding.verified_screen_alpha;
    record.isolated_instrument_surface = binding.isolated_instrument_surface;
    record.region_x = binding.region.x;
    record.region_y = binding.region.y;
    record.region_width = binding.region.width;
    record.region_height = binding.region.height;
    record.region_alpha = static_cast<std::uint32_t>(binding.region.alpha);
    record.width = binding.geometry.width;
    record.height = binding.geometry.height;
    record.stride_bytes = binding.geometry.stride_bytes;
    record.rotation_degrees = binding.geometry.rotation_degrees;
    record.format = static_cast<std::uint32_t>(binding.geometry.format);
    fill(record.session, sizeof(record.session), k.session, "session");
    fill(record.android_boot, sizeof(record.android_boot), k.android_boot, "android boot");
    fill(record.qnx_boot, sizeof(record.qnx_boot), k.qnx_boot, "qnx boot");
    fill(record.screen_nonce_digits, sizeof(record.screen_nonce_digits), k.screen_nonce,
         "worker nonce");
    fill(record.window, sizeof(record.window), s.window, "window");
    fill(record.layer, sizeof(record.layer), s.layer, "layer");
    fill(record.channel, sizeof(record.channel), s.channel, "channel");
    fill(record.activity, sizeof(record.activity), s.activity, "activity");
    fill(record.producer_clock, sizeof(record.producer_clock), binding.producer_clock,
         "producer clock");
}

media::NavigationBinding restore(const Record &record) {
    media::NavigationBinding binding;
    auto &k = binding.key;
    auto &s = k.surface;

    k.ivc = record.ivc;
    k.show = record.show;
    k.android_generation = record.android_generation;
    k.qnx_generation = record.qnx_generation;
    k.subscriber_pid = static_cast<unsigned>(record.subscriber_pid);
    k.subscriber_uid = static_cast<unsigned>(record.subscriber_uid);
    k.subscriber_start = record.subscriber_start;
    k.registration = static_cast<unsigned>(record.registration);
    k.screen_pid = static_cast<unsigned>(record.screen_pid);
    k.screen_incarnation = record.screen_incarnation;
    k.screen_nonce = text(record.screen_nonce_digits, sizeof(record.screen_nonce_digits));
    s.logical_display = static_cast<unsigned>(record.logical_display);
    s.owner_pid = static_cast<unsigned>(record.owner_pid);
    s.owner_uid = static_cast<unsigned>(record.owner_uid);
    s.owner_start = record.owner_start;

    if (record.view != 1 && record.view != 4) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "record view");
    }

    k.view = record.view == 1 ? media::NavigationView::small : media::NavigationView::full;
    k.seq8 = static_cast<std::uint8_t>(record.seq8);
    binding.attachment.observation = record.observation;
    binding.attachment.event = record.surface_event;
    binding.receipt.publication = record.publication;
    binding.receipt.submitted = flag(record.submitted, "receipt") != 0;
    // The published binding keeps the receipt and the attachment on the same
    // observation and surface event; Writer::publish rejects any other binding.
    binding.receipt.observation = record.observation;
    binding.receipt.surface_event = record.surface_event;
    binding.opened = media::ReadClock::time_point(std::chrono::nanoseconds(record.opened_ns));
    binding.max_age = std::chrono::nanoseconds(record.max_age_ns);
    binding.producer_floor_ns = record.floor_ns;
    binding.nav = flag(record.nav, "nav") != 0;
    binding.ivicast = flag(record.ivicast, "ivicast") != 0;
    binding.verified_screen_alpha = flag(record.verified_screen_alpha, "alpha proof") != 0;
    binding.isolated_instrument_surface = flag(record.isolated_instrument_surface,
                                               "surface proof") != 0;

    if (record.region_alpha != static_cast<std::uint32_t>(media::ScreenAlpha::straight) &&
        record.region_alpha != static_cast<std::uint32_t>(media::ScreenAlpha::premultiplied)) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "record region alpha");
    }

    binding.region.x = record.region_x;
    binding.region.y = record.region_y;
    binding.region.width = record.region_width;
    binding.region.height = record.region_height;
    binding.region.alpha = static_cast<media::ScreenAlpha>(record.region_alpha);

    if (record.format > 1 || record.rotation_degrees >= 360 || record.rotation_degrees % 90) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "record geometry");
    }

    binding.geometry.width = record.width;
    binding.geometry.height = record.height;
    binding.geometry.stride_bytes = record.stride_bytes;
    binding.geometry.rotation_degrees = record.rotation_degrees;
    binding.geometry.format = record.format == 0 ? media::PixelLayout::rgba8888
                                                 : media::PixelLayout::bgra8888;
    k.session = text(record.session, sizeof(record.session));
    k.android_boot = text(record.android_boot, sizeof(record.android_boot));
    k.qnx_boot = text(record.qnx_boot, sizeof(record.qnx_boot));
    s.window = text(record.window, sizeof(record.window));
    s.layer = text(record.layer, sizeof(record.layer));
    s.channel = text(record.channel, sizeof(record.channel));
    s.activity = text(record.activity, sizeof(record.activity));
    binding.producer_clock = text(record.producer_clock, sizeof(record.producer_clock));
    binding.attachment.key = k;
    binding.receipt.key = k;

    return binding;
}

bool same_binding(const Record &a, const Record &b) {
    return a.ivc == b.ivc && a.show == b.show && a.android_generation == b.android_generation &&
           a.qnx_generation == b.qnx_generation && a.subscriber_pid == b.subscriber_pid &&
           a.subscriber_uid == b.subscriber_uid && a.subscriber_start == b.subscriber_start &&
           a.registration == b.registration && a.screen_pid == b.screen_pid &&
           a.screen_incarnation == b.screen_incarnation &&
           std::memcmp(a.screen_nonce_digits, b.screen_nonce_digits, 32) == 0 &&
           a.logical_display == b.logical_display && a.owner_pid == b.owner_pid &&
           a.owner_uid == b.owner_uid && a.owner_start == b.owner_start && a.view == b.view &&
           a.seq8 == b.seq8 && a.observation == b.observation &&
           a.surface_event == b.surface_event && a.publication == b.publication &&
           a.submitted == b.submitted && a.opened_ns == b.opened_ns &&
           a.max_age_ns == b.max_age_ns && a.floor_ns == b.floor_ns && a.nav == b.nav &&
           a.ivicast == b.ivicast && a.verified_screen_alpha == b.verified_screen_alpha &&
           a.isolated_instrument_surface == b.isolated_instrument_surface &&
           a.region_x == b.region_x && a.region_y == b.region_y &&
           a.region_width == b.region_width && a.region_height == b.region_height &&
           a.region_alpha == b.region_alpha && a.width == b.width && a.height == b.height &&
           a.stride_bytes == b.stride_bytes && a.rotation_degrees == b.rotation_degrees &&
           a.format == b.format && std::memcmp(a.session, b.session, 64) == 0 &&
           std::memcmp(a.android_boot, b.android_boot, 64) == 0 &&
           std::memcmp(a.qnx_boot, b.qnx_boot, 64) == 0 &&
           std::memcmp(a.window, b.window, 256) == 0 && std::memcmp(a.layer, b.layer, 256) == 0 &&
           std::memcmp(a.channel, b.channel, 64) == 0 &&
           std::memcmp(a.activity, b.activity, 128) == 0 &&
           std::memcmp(a.producer_clock, b.producer_clock, 32) == 0;
}

void validate_header(Header &header, bool shared) {
    if (acquire(header.magic_value) != magic || header.version != (shared ? 2u : 1u) ||
        header.header_bytes != header_bytes || header.slot_count != slots ||
        header.file_bytes != extent(shared) || header.slot_bytes != slot_extent(shared) ||
        header.record_bytes != (shared ? sizeof(Latch) : sizeof(Record)) ||
        header.pixel_bytes_low != capacity(shared) || header.reserved) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation backing ABI");
    }
}
} // namespace

struct Writer::Impl {
    std::mutex mutex, transfer;
    Mapping map;
    std::uint64_t generation = 0;
    DisplayLease lease{};
    Latch previous{};

    void publish(const media::NavigationBinding &binding,
                 const std::optional<media::NavigationFrame> &frame, std::uint64_t producer_now,
                 std::uint32_t kind) {
        if (map.shared ||
            (frame && (frame->pixels.size() > pixel_capacity || !frame->pixels.size()))) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "frame extent");
        }

        if (!producer_now) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "producer sample");
        }

        if (kind == kind_frame && (binding.attachment.observation != binding.receipt.observation ||
                                   binding.attachment.event != binding.receipt.surface_event)) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "receipt does not match the attachment");
        }

        const auto next = ++generation;
        auto &record = map.record(next);
        release(record.stamp, next * 2 + 1);
        record.kind = kind;
        record.frame_number = frame ? frame->number : 0;
        record.producer_ns = frame ? frame->producer_ns : 0;
        record.producer_now = producer_now;
        record.read_ns = frame ? static_cast<std::uint64_t>(
                                         std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                 frame->read.time_since_epoch())
                                                 .count())
                               : 0;
        record.frame_bytes = frame ? frame->pixels.size() : 0;

        if (kind == kind_frame) {
            store(record, binding);

            if (frame) {
                std::memcpy(map.pixels(next), frame->pixels.data(), frame->pixels.size());
            }
        }

        release(record.stamp, next * 2 + 2);
        release(map.header().published, next);
    }
};

Writer::Writer(std::filesystem::path path, bool shared) : impl_(std::make_unique<Impl>()) {
    impl_->map.shared = shared;

    if (std::filesystem::exists(path) || std::filesystem::is_symlink(path)) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation producer already exists");
    }

    // An interrupted writer can leave its staging name behind in this session.
    std::random_device random;
    const auto high = std::uint64_t(random()) << 32;
    std::array<char, 16> suffix{};
    const auto end =
            std::to_chars(suffix.data(), suffix.data() + suffix.size(), high | random(), 16).ptr;
    const auto pending = path.parent_path() / (".n" + std::string(suffix.data(), end));
    struct PendingCleanup {
        Mapping &map;
        const std::filesystem::path &name;
        bool published = false;

        ~PendingCleanup() {
            if (!published && map.view.current(name) == os::FileView::Identity::same) {
                map.reset(); // Windows can remove the file once the view is closed.
                std::error_code ignored;
                std::filesystem::remove(name, ignored);
            }
        }
    } cleanup{impl_->map, pending};

    switch (impl_->map.view.open(pending, extent(shared), true, true)) {
    case os::FileView::Opening::opened:
        impl_->map.data = impl_->map.view.data();
        break;
    default:
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation backing create failed");
    }

    auto &header = impl_->map.header();
    std::memset(reinterpret_cast<void *>(&header), 0, header_bytes);
    header.magic_value = magic;
    header.version = shared ? 2 : 1;
    header.header_bytes = header_bytes;
    header.slot_count = slots;
    header.file_bytes = extent(shared);
    header.slot_bytes = slot_extent(shared);
    header.record_bytes = shared ? sizeof(Latch) : sizeof(Record);
    header.pixel_bytes_low = capacity(shared);
    validate_header(header, shared);
    release(header.published, 0);

    if (impl_->map.view.current(pending) != os::FileView::Identity::same) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation pending ownership");
    }

    switch (os::publish_new_name(pending, path)) {
    case os::Publication::published:
        cleanup.published = true;
        break;
    case os::Publication::publish_failed:
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation backing publish");
    case os::Publication::release_failed:
        break;
    }

    if (!cleanup.published) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "navigation backing publish release");
    }
}

Writer::~Writer() = default;

void Writer::publish(const media::NavigationBinding &binding,
                     const std::optional<media::NavigationFrame> &frame,
                     std::uint64_t producer_now) {
    std::lock_guard lock(impl_->mutex);

    impl_->publish(binding, frame, producer_now, kind_frame);
}

void Writer::display(const DisplayLease &lease) {
    std::lock_guard lock(impl_->mutex);

    if (!impl_->map.shared || !impl_->map.data) {
        throw VoyemuError("NAVIGATION_TRANSPORT", "display lease requires a shared backing");
    }

    auto &h = impl_->map.header();
    auto stamp = std::atomic_ref(h.lease_stamp);

    stamp.fetch_add(1, std::memory_order_acq_rel);

    if (!lease.show || lease.show != impl_->lease.show ||
        lease.opened_ns != impl_->lease.opened_ns) {
        release(h.published, 0);
        impl_->previous = {};
    }

    impl_->lease = lease;
    const std::array fields{lease.show,         lease.android_generation, lease.android_pid,
                            lease.screen_nonce, lease.opened_ns,          lease.expires_ns};

    for (std::size_t i = 0; i < fields.size(); ++i) {
        release(h.lease[i], fields[i]);
    }

    stamp.fetch_add(1, std::memory_order_release);
}

Import Writer::import_display(const DisplayLease &lease, std::uint64_t qnx,
                              const DisplayInputs &inputs) {
    using namespace graphics;
    auto &p = *impl_;

    if (!p.map.shared || !lease.show || !lease.screen_nonce || !lease.opened_ns || !qnx) {
        return Import::lost;
    }

    if (!inputs.android || !inputs.cluster) {
        return Import::missing;
    }

    // Never hold the relay lock across an acquire fence. STOP can arrive during
    // either wait; do not request a second buffer on an already retired show.
    const auto leased = [&] {
        std::lock_guard lock(p.mutex);
        const auto now = ns(DisplayClock::now());

        return p.map.data && p.lease == lease && lease.opened_ns <= now && now < lease.expires_ns;
    };

    if (!leased()) {
        return Import::lost;
    }

    const auto u = inputs.android(lease);

    if (!u.pin || !u.current || u.planes.size() != 1 || !u.current() || !leased()) {
        return Import::lost;
    }

    const auto &la = u.planes.front();

    if (la.route != la_output || la.owner.pid != lease.android_pid ||
        la.owner.generation != lease.android_generation ||
        !valid_plane(la, true, DisplayClock::now())) {
        return Import::lost;
    }

    const auto q = inputs.cluster(lease);

    if (!q.pin || !q.current || (q.planes.size() != 1 && q.planes.size() != 2) || !q.current() ||
        !u.current() || !leased()) {
        return Import::lost;
    }

    std::array<const DisplayPlane *, 3> ordered{&la, &q.planes.front(), nullptr};

    if (q.planes.size() == 2) {
        ordered[2] = &q.planes.back();

        if (ordered[1]->route == cluster_overlay) {
            std::swap(ordered[1], ordered[2]);
        }
    }

    if (ordered[1]->route != cluster_base || ordered[1]->owner.generation != qnx ||
        (ordered[2] &&
         (ordered[2]->route != cluster_overlay || ordered[2]->owner != ordered[1]->owner ||
          ordered[2]->buffer == ordered[1]->buffer || ordered[2]->commit != ordered[1]->commit))) {
        return Import::lost;
    }

    Latch next{};
    next.show = lease.show;
    next.opened = lease.opened_ns;
    next.count = 1 + q.planes.size();
    const auto now = DisplayClock::now();
    auto deadline = lease.expires_ns;
    bool predates_show = false;

    for (std::size_t i = 0; i < next.count; ++i) {
        const auto &s = *ordered[i];

        if (!valid_plane(s, i == 0, now)) {
            return Import::lost;
        }

        predates_show |= ns(s.sampled) < lease.opened_ns;
        deadline = std::min(deadline, ns(s.expires));
        next.planes[i] = {s.route,       s.owner,  s.buffer, s.commit, ns(s.sampled),
                          ns(s.expires), s.stride, s.format, s.alpha};
    }

    std::lock_guard transfer(p.transfer);
    std::uint64_t revision;
    {
        std::lock_guard lock(p.mutex);

        if (!p.map.data || p.lease != lease || ns(DisplayClock::now()) >= deadline) {
            return Import::lost;
        }

        // A newly admitted show races the first independent Android and WFD
        // posts. Never import a pre-show latch, or wait past its own expiry.
        if (predates_show) {
            return p.previous.show ? Import::lost : Import::waiting;
        }

        if (p.previous.show) {
            for (unsigned i = 0; i < 2; ++i) {
                const auto &a = p.previous.planes[i], &b = next.planes[i];

                if (a.owner != b.owner || a.commit > b.commit || b.sampled < a.sampled ||
                    (a.commit == b.commit &&
                     (a != b || (i && next.planes[2] != p.previous.planes[2])))) {
                    return Import::lost;
                }
            }

            if (next.planes == p.previous.planes) {
                return Import::unchanged;
            }
        }

        revision = p.generation + 1;
    }
    auto &slot = p.map.latch(revision);
    release(slot.stamp, revision * 2 + 1);
    slot.show = next.show;
    slot.opened = next.opened;
    slot.count = next.count;
    slot.planes = next.planes;
    auto *dst = reinterpret_cast<std::byte *>(&slot) + sizeof(Latch);

    for (std::size_t i = 0; i < next.count; ++i) {
        const auto &s = *ordered[i];

        for (unsigned y = 0; y < frames::height; ++y) {
            std::memcpy(dst, s.pixels.data() + std::size_t(y) * s.stride, frames::stride);
            dst += frames::stride;
        }
    }

    if (!u.current() || !q.current()) {
        return Import::lost;
    }

    std::lock_guard lock(p.mutex);

    if (p.lease != lease || ns(DisplayClock::now()) >= deadline) {
        return Import::lost;
    }

    p.generation = revision;
    p.previous = next;
    release(slot.stamp, revision * 2 + 2);
    release(p.map.header().published, revision);

    return Import::committed;
}

void Writer::revoke() {
    if (impl_->map.shared) {
        display({});

        return;
    }

    std::lock_guard lock(impl_->mutex);

    impl_->publish(media::NavigationBinding{}, {}, 1, kind_revoke);
}

void Writer::close_backing(const std::filesystem::path &path) {
    std::scoped_lock lock(impl_->transfer, impl_->mutex);

    if (impl_->map.view.current(path) == os::FileView::Identity::same) {
        impl_->map.reset();
        std::error_code error;
        std::filesystem::remove(path, error);

        if (error) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "cannot retire navigation backing");
        }
    }
}

struct Reader::Impl {
    std::filesystem::path path;
    Mapping map;
    bool applied_identity = false;
    Record identity{};
    std::uint64_t applied = 0, sample = 0;

    bool reopen() {
        switch (map.view.open(path, extent(map.shared), false, false)) {
        case os::FileView::Opening::opened:
            map.data = map.view.data();
            validate_header(map.header(), map.shared);

            return true;
        case os::FileView::Opening::absent:
            map.reset();

            return false;
        default:
            throw VoyemuError("NAVIGATION_TRANSPORT", "navigation backing open failed");
        }
    }
};

Reader::Reader(std::filesystem::path path, bool shared) : impl_(std::make_unique<Impl>()) {
    impl_->map.shared = shared;
    impl_->path = std::move(path);
    impl_->reopen();
}

Reader::~Reader() = default;

DisplayLease Reader::display() const {
    auto &map = impl_->map;

    if (!map.shared || !map.data || !acquire(map.header().lease[0]) ||
        map.view.current(impl_->path) != os::FileView::Identity::same) {
        return {};
    }

    auto &h = map.header();

    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const auto stamp = acquire(h.lease_stamp);

        if (stamp % 2) {
            continue;
        }

        const DisplayLease lease{acquire(h.lease[0]), acquire(h.lease[1]), acquire(h.lease[2]),
                                 acquire(h.lease[3]), acquire(h.lease[4]), acquire(h.lease[5])};

        if (stamp == acquire(h.lease_stamp)) {
            return lease;
        }
    }

    return {};
}

bool Reader::current(std::uint64_t revision) const {
    auto &map = impl_->map;

    return map.shared && map.data && revision && acquire(map.header().published) == revision &&
           acquire(map.latch(revision).stamp) == revision * 2 + 2;
}

bool Reader::read_display(const DisplayLease &lease, DisplayUpdate &out) {
    auto &p = *impl_;

    if (!p.map.shared || !p.map.data || !lease.show) {
        return false;
    }

    const auto revision = acquire(p.map.header().published);

    if (revision <= p.applied || !current(revision)) {
        return false;
    }

    const auto &slot = p.map.latch(revision);
    const auto copy = slot;

    if (copy.count < 2 || copy.count > 3 || copy.show != lease.show ||
        copy.opened != lease.opened_ns) {
        return false;
    }

    out.storage.resize(copy.count * frames::pixel_bytes);
    std::memcpy(out.storage.data(), reinterpret_cast<const std::byte *>(&slot) + sizeof(Latch),
                out.storage.size());

    if (!current(revision)) {
        return false;
    }

    out.revision = p.applied = revision;
    out.binding = {copy.planes[0].owner, copy.planes[1].owner, copy.show};
    out.count = copy.count;

    for (std::size_t i = 0; i < copy.count; ++i) {
        const auto &s = copy.planes[i];
        out.planes[i] = {
                s.route,
                s.owner,
                s.buffer,
                s.commit,
                frames::width,
                frames::height,
                frames::stride,
                s.format,
                s.alpha,
                graphics::DisplayClock::time_point(std::chrono::nanoseconds(s.sampled)),
                graphics::DisplayClock::time_point(std::chrono::nanoseconds(s.expires)),
                std::span(out.storage).subspan(i * frames::pixel_bytes, frames::pixel_bytes)};
    }

    return true;
}

std::optional<Reader::Update> Reader::latest() {
    auto &impl = *impl_;

    if (impl.map.shared) {
        return {};
    }

    const auto identity = impl.map.data ? impl.map.view.current(impl.path)
                                        : os::FileView::Identity::same;

    if (identity != os::FileView::Identity::same) {
        const auto retired = impl.applied_identity;
        impl.map.reset();
        impl.applied_identity = false;
        impl.sample = impl.applied = 0;

        if (retired && identity != os::FileView::Identity::replaced) {
            Update lost;
            lost.revoked = true;

            return lost;
        }
    }

    if (!impl.map.data && !impl.reopen()) {
        return {};
    }

    auto published = acquire(impl.map.header().published);

    if (published <= impl.applied) {
        return {};
    }

    Update update;
    media::NavigationFrame frame;
    bool have_frame = false;

    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        auto &record = impl.map.record(published);

        if (impl.map.data == nullptr) {
            return {};
        }

        if (acquire(record.stamp) != published * 2 + 2 ||
            acquire(impl.map.header().published) != published) {
            published = acquire(impl.map.header().published);

            if (published <= impl.applied) {
                return {};
            }

            continue;
        }

        if (record.frame_bytes > pixel_capacity) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "record frame extent");
        }

        Record copy = record;
        media::Bytes pixels;

        if (record.frame_bytes) {
            pixels.resize(record.frame_bytes);
            std::memcpy(pixels.data(), impl.map.pixels(published), pixels.size());
        }

        if (acquire(impl.map.record(published).stamp) != published * 2 + 2 ||
            acquire(impl.map.header().published) != published) {
            continue; // The writer reused this slot during the read.
        }

        if (copy.kind == kind_revoke) {
            impl.applied = published;
            impl.applied_identity = false;
            impl.sample = copy.producer_now;
            update.revoked = true;

            return update;
        }

        if (copy.kind != kind_frame) {
            throw VoyemuError("NAVIGATION_TRANSPORT", "record kind");
        }

        media::NavigationBinding binding = restore(copy);

        if (copy.frame_bytes) {
            const auto &g = binding.geometry;

            if (!copy.frame_number || !copy.producer_ns || !copy.read_ns ||
                copy.frame_bytes != static_cast<std::uint64_t>(g.stride_bytes) * g.height) {
                throw VoyemuError("NAVIGATION_TRANSPORT", "record frame identity");
            }

            media::NavigationFrame decoded;
            decoded.key = binding.key;
            decoded.geometry = g;
            decoded.number = copy.frame_number;
            decoded.producer_ns = copy.producer_ns;
            decoded.producer_clock = binding.producer_clock;
            decoded.read = media::ReadClock::time_point(std::chrono::nanoseconds(copy.read_ns));
            decoded.pixels = std::move(pixels);
            frame = std::move(decoded);
            have_frame = true;
        }

        const bool changed = !impl.applied_identity || !same_binding(impl.identity, copy);
        impl.identity = copy;
        impl.applied_identity = true;
        impl.applied = published;
        impl.sample = copy.producer_now;

        if (changed) {
            update.binding = std::move(binding);
        }

        if (have_frame) {
            update.frame = std::move(frame);
        }

        update.producer_now = copy.producer_now;

        return update;
    }

    return {};
}

std::uint64_t Reader::producer_sample() const {
    return impl_->sample;
}
} // namespace voyemu::navi

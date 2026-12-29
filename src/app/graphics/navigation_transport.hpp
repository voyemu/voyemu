#pragma once
#include "runtime/navigation_source.hpp"
#include "shared_display.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace voyemu::navi {
// Private latest-value transport between the Session producer and one graphics
// worker. One writer per CanBus incarnation; one reader per _graphics process.
// The backing owns nothing: it carries identity, generations and revocation.
inline constexpr std::size_t pixel_capacity = media::maximum_pixel_bytes;
inline constexpr unsigned slots = 2;

// Packed record ABI, little-endian on every host that shares the backing
// (macOS arm64, Linux x64, Windows x64). No identity is derived from another
// identity's number: every key field travels in its own named field.
struct alignas(64) Record {
    std::uint64_t stamp, generation;
    std::uint32_t kind; // 1 binding+frame, 2 revocation
    std::uint32_t reserved;
    // key
    std::uint64_t ivc, show, android_generation, qnx_generation;
    std::uint64_t subscriber_pid, subscriber_uid, subscriber_start, registration;
    std::uint64_t screen_pid, screen_incarnation, logical_display;
    std::uint64_t owner_pid, owner_uid, owner_start;
    std::uint32_t view, seq8;
    // binding
    std::uint64_t observation, surface_event, publication, submitted;
    std::uint64_t opened_ns, max_age_ns, floor_ns;
    std::uint32_t nav, ivicast, verified_screen_alpha, isolated_instrument_surface;
    std::uint32_t region_x, region_y, region_width, region_height, region_alpha;
    // geometry
    std::uint32_t width, height, stride_bytes, rotation_degrees, format;
    // frame
    std::uint64_t frame_number, producer_ns, producer_now, read_ns, frame_bytes;
    char session[64], android_boot[64], qnx_boot[64], screen_nonce_digits[32];
    char window[256], layer[256], channel[64], activity[128], producer_clock[32];
};
static_assert(sizeof(Record) == 1280, "Navigation record ABI");

// Live ownership of a shared display. A lease is not a frame or an acknowledgement.
// It fences two independent importers and is renewed only by the owning Session.
struct DisplayLease {
    std::uint64_t show{}, android_generation{}, android_pid{}, screen_nonce{}, opened_ns{},
            expires_ns{};
    bool operator==(const DisplayLease &) const = default;
};

// Host-only boundary. An acquire returns a complete active set for one client,
// never a pending bind. The pin owns the mappings until the last reference is
// dropped, including failure paths. No guest address or handle crosses IPC.
struct Scanout {
    std::shared_ptr<const void> pin;
    std::vector<graphics::DisplayPlane> planes;
    std::function<bool()> current;
};
struct DisplayInputs {
    using Acquire = std::function<Scanout(const DisplayLease &)>;
    Acquire android, cluster;
};
enum class Import {
    missing,
    lost,
    waiting,
    unchanged,
    committed
};
struct DisplayUpdate {
    DisplayUpdate() = default;
    DisplayUpdate(const DisplayUpdate &) = delete;
    DisplayUpdate &operator=(const DisplayUpdate &) = delete;
    std::uint64_t revision{};
    graphics::DisplayBinding binding{};
    std::array<graphics::DisplayPlane, 3> planes{};
    std::size_t count{};
    std::vector<std::byte> storage;
};

class Writer {
public:
    explicit Writer(std::filesystem::path, bool shared = false);
    ~Writer();
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;
    // frame and producer_now are optional: a record without a frame carries a
    // fresh binding only. The same binding may be republished with each frame.
    void publish(const media::NavigationBinding &binding,
                 const std::optional<media::NavigationFrame> &frame, std::uint64_t producer_now);
    // Retires the current show for every reader; a later publish starts a new generation.
    void revoke();
    void display(const DisplayLease &);
    Import import_display(const DisplayLease &, std::uint64_t qnx_generation,
                          const DisplayInputs &);
    // Only after the owning generation has stopped all readers.
    void close_backing(const std::filesystem::path &path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The reader exposes only the latest complete record. It reports each identity
// change exactly once and keeps sampling the last producer clock.
class Reader {
public:
    struct Update {
        bool revoked = false;
        // Present only when the binding identity changed since the last applied update.
        std::optional<media::NavigationBinding> binding;
        // Present when the record carried a frame.
        std::optional<media::NavigationFrame> frame;
        std::uint64_t producer_now = 0;
    };
    explicit Reader(std::filesystem::path, bool shared = false);
    bool read_display(const DisplayLease &, DisplayUpdate &);
    bool current(std::uint64_t revision) const;
    ~Reader();
    Reader(const Reader &) = delete;
    Reader &operator=(const Reader &) = delete;
    std::optional<Update> latest();
    std::uint64_t producer_sample() const;
    DisplayLease display() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace voyemu::navi

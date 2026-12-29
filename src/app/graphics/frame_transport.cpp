#include "frame_transport.hpp"
#include "check.hpp"
#include "error.hpp"
#include "little_endian.hpp"
#include "os/file_view.hpp"
#include "os/fs.hpp"
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>

namespace voyemu::frames {
namespace {
constexpr std::uint64_t magic = 0x3152474246585156ULL;
struct alignas(64) Header {
    std::uint64_t magic_value;
    std::uint32_t version, header_bytes, width, height, stride, slot_count;
    std::uint64_t file_bytes, slot_bytes;
    alignas(64) std::uint64_t published;
};
struct alignas(64) Slot {
    std::uint64_t stamp, sequence, timestamp_ns;
    std::uint32_t width, height, stride;
    FrameKind kind;
    std::uint64_t expires_ns;
};

bool expired(std::uint64_t deadline) {
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();

    return deadline <= static_cast<std::uint64_t>(now);
}

static_assert(sizeof(Header) == 128 && sizeof(Slot) == 64);
constexpr std::size_t slot_bytes = sizeof(Slot) + pixel_bytes;
constexpr std::size_t file_bytes = sizeof(Header) + slots * slot_bytes;

std::uint64_t acquire(std::uint64_t &value) {
    return std::atomic_ref(value).load(std::memory_order_acquire);
}

void release(std::uint64_t &value, std::uint64_t replacement) {
    std::atomic_ref(value).store(replacement, std::memory_order_release);
}

static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Shared transport needs lock-free 64-bit atomics");
struct Mapping {
    os::FileView view;
    std::byte *data = nullptr;

    void reset() {
        view.reset();
        data = nullptr;
    }

    bool open(const std::filesystem::path &path, bool create, bool writable = false) {
        using Opening = os::FileView::Opening;

        switch (view.open(path, file_bytes, create, writable || create)) {
        case Opening::opened:
            data = view.data();

            return true;
        case Opening::absent:
            reset();

            return false;
        case Opening::open_failed:
            throw VoyemuError("FRAME_TRANSPORT", "Frame backing open failed");
        case Opening::not_ordinary:
            throw VoyemuError("FRAME_TRANSPORT", "Frame backing ownership");
        case Opening::resize_failed:
            throw VoyemuError("FRAME_TRANSPORT", "Frame backing resize");
        case Opening::extent_differs:
            throw VoyemuError("FRAME_TRANSPORT", "Frame backing extent");
        case Opening::mapping_failed:
            throw VoyemuError("FRAME_TRANSPORT", "Frame mapping failed");
        case Opening::view_failed:
            break;
        }

        throw VoyemuError("FRAME_TRANSPORT", "Frame view failed");
    }

    bool current(const std::filesystem::path &path) {
        using Identity = os::FileView::Identity;

        switch (view.current(path)) {
        case Identity::same:
            return true;
        case Identity::replaced:
        case Identity::absent:
            return false;
        case Identity::not_ordinary:
            throw VoyemuError("FRAME_TRANSPORT", "Frame backing ownership");
        case Identity::identity_failed:
            break;
        }

        throw VoyemuError("FRAME_TRANSPORT", "Frame backing identity");
    }

    Header &header() {
        return *reinterpret_cast<Header *>(data);
    }

    Slot &slot(std::uint64_t seq) {
        return *reinterpret_cast<Slot *>(data + sizeof(Header) + (seq % slots) * slot_bytes);
    }

    std::byte *pixels(std::uint64_t seq) {
        return reinterpret_cast<std::byte *>(&slot(seq)) + sizeof(Slot);
    }

    void validate() {
        auto &h = header();

        if (acquire(h.magic_value) != magic || h.version != 1 || h.header_bytes != sizeof(Header) ||
            h.width != width || h.height != height || h.stride != stride || h.slot_count != slots ||
            h.file_bytes != file_bytes || h.slot_bytes != slot_bytes) {
            throw VoyemuError("FRAME_TRANSPORT", "Frame ABI geometry");
        }
    }
};

std::uint32_t u32(std::span<const std::byte> b, std::size_t at) {
    return std::uint32_t(le_read(b, at, 4, Check{"FRAME_TRANSPORT"}, "Screen header extent"));
}

std::uint16_t u16(std::span<const std::byte> b, std::size_t at) {
    return std::uint16_t(le_read(b, at, 2, Check{"FRAME_TRANSPORT"}, "Screen header extent"));
}
} // namespace
struct Writer::Impl {
    Mapping map;
    std::uint64_t last = 0;
};

Writer::Writer(const std::filesystem::path &path) : impl_(std::make_unique<Impl>()) {
    if (std::filesystem::exists(path) || std::filesystem::is_symlink(path)) {
        throw VoyemuError("FRAME_TRANSPORT", "Frame producer already exists");
    }

    // An interrupted writer can leave its staging name behind in this session.
    std::random_device random;
    const auto high = std::uint64_t(random()) << 32;
    std::array<char, 16> suffix{};
    const auto end =
            std::to_chars(suffix.data(), suffix.data() + suffix.size(), high | random(), 16).ptr;
    // Keep the sibling name within the length of frame.bgra.pending on Windows.
    const auto pending = path.parent_path() / (".f" + std::string(suffix.data(), end));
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

    impl_->map.open(pending, true);
    auto &h = impl_->map.header();
    std::memset(impl_->map.data, 0, sizeof(Header));
    h.version = 1;
    h.header_bytes = sizeof(Header);
    h.width = width;
    h.height = height;
    h.stride = stride;
    h.slot_count = slots;
    h.file_bytes = file_bytes;
    h.slot_bytes = slot_bytes;
    release(h.magic_value, magic);

    if (!impl_->map.current(pending)) {
        throw VoyemuError("FRAME_TRANSPORT", "Frame pending ownership");
    }

    switch (os::publish_new_name(pending, path)) {
    case os::Publication::published:
        cleanup.published = true;

        return;
    case os::Publication::publish_failed:
        throw VoyemuError("FRAME_TRANSPORT", "Frame backing publish");
    case os::Publication::release_failed:
        break;
    }

    throw VoyemuError("FRAME_TRANSPORT", "Frame pending release");
}

Writer::~Writer() = default;

bool Writer::current(const std::filesystem::path &path) const {
    return impl_->map.current(path);
}

bool Writer::publish(std::span<const std::byte> bytes, std::uint64_t sequence,
                     std::uint64_t timestamp_ns, FrameKind kind, std::uint64_t expires_ns,
                     const std::function<bool()> &current) {
    if ((kind == FrameKind::shared_display ? !expires_ns : expires_ns != 0) ||
        bytes.size() != pixel_bytes || !sequence || sequence <= impl_->last ||
        sequence > std::numeric_limits<std::uint64_t>::max() / 2) {
        throw VoyemuError("FRAME_TRANSPORT", "Frame publish sequence/extent");
    }

    auto &slot = impl_->map.slot(sequence);
    // Sequential fence keeps writes to pixels after the in-progress marker.
    std::atomic_ref(slot.stamp).store(sequence * 2 + 1, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    slot.sequence = sequence;
    slot.timestamp_ns = timestamp_ns;
    slot.width = width;
    slot.height = height;
    slot.stride = stride;
    slot.kind = kind;
    slot.expires_ns = expires_ns;
    std::memcpy(impl_->map.pixels(sequence), bytes.data(), bytes.size());
    impl_->last = sequence;

    if ((current && !current()) ||
        (expires_ns && (expires_ns <= timestamp_ns || expired(expires_ns)))) {
        withdraw();

        return false;
    }

    release(slot.stamp, sequence * 2);
    release(impl_->map.header().published, sequence);

    return true;
}

void Writer::withdraw() {
    release(impl_->map.header().published, 0);
}

void invalidate(const std::filesystem::path &path) {
    Mapping map;

    if (!map.open(path, false, true)) {
        return;
    }

    map.validate();
    release(map.header().published, 0);
}

struct Reader::Impl {
    std::filesystem::path path;
    Mapping map;
    std::vector<std::byte> scratch;
    bool restarted = false, available = false;
    std::uint64_t revision = 0;

    explicit Impl(std::filesystem::path p) : path(std::move(p)) {}
};

Reader::Reader(std::filesystem::path path) : impl_(std::make_unique<Impl>(std::move(path))) {}

Reader::~Reader() = default;

bool Reader::invalidated() const {
    return !impl_->available;
}

std::uint64_t Reader::revision() const {
    return impl_->revision;
}

std::optional<Frame> Reader::read_latest(std::uint64_t after) {
    Frame frame;

    if (!read_latest(frame, after)) {
        return std::nullopt;
    }

    return frame;
}

bool Reader::read_latest(Frame &destination, std::uint64_t after) {
    if (impl_->map.data && !impl_->map.current(impl_->path)) {
        impl_->map.reset();
        impl_->restarted = true;
        impl_->available = false;
        ++impl_->revision;
    }

    if (!impl_->map.data && !impl_->map.open(impl_->path, false)) {
        return false;
    }

    impl_->map.validate();

    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const auto seq = acquire(impl_->map.header().published);

        if (!seq) {
            if (impl_->available) {
                ++impl_->revision;
            }

            impl_->available = false;

            return false;
        }

        if (seq > std::numeric_limits<std::uint64_t>::max() / 2) {
            return false;
        }

        auto &s = impl_->map.slot(seq);

        if (acquire(s.stamp) != seq * 2) {
            continue;
        }

        Frame frame;
        frame.sequence = s.sequence;
        frame.timestamp_ns = s.timestamp_ns;
        frame.width = s.width;
        frame.height = s.height;
        frame.stride = s.stride;
        frame.kind = s.kind;

        if (frame.sequence != seq || frame.width != width || frame.height != height ||
            frame.stride != stride ||
            (frame.kind != FrameKind::original && frame.kind != FrameKind::guest_composed &&
             frame.kind != FrameKind::shared_display)) {
            // A writer may have reused this slot after the first stamp read.
            if (acquire(s.stamp) != seq * 2 || acquire(impl_->map.header().published) != seq) {
                continue;
            }

            throw VoyemuError("FRAME_TRANSPORT", "Frame slot geometry");
        }

        // Even an unchanged cursor must observe expiry when a worker stalls.
        const auto deadline = frame.kind == FrameKind::shared_display ? s.expires_ns : 0;

        if (frame.kind == FrameKind::shared_display && expired(deadline)) {
            if (acquire(s.stamp) != seq * 2 || acquire(impl_->map.header().published) != seq) {
                continue;
            }

            if (impl_->available) {
                ++impl_->revision;
            }

            impl_->available = false;

            return false;
        }

        if (seq <= (impl_->restarted ? 0 : after)) {
            return false;
        }

        impl_->scratch.resize(pixel_bytes);
        std::memcpy(impl_->scratch.data(), impl_->map.pixels(seq), pixel_bytes);
        std::atomic_thread_fence(std::memory_order_acquire);

        if (!impl_->map.current(impl_->path)) {
            impl_->map.reset();
            impl_->restarted = true;
            impl_->available = false;
            ++impl_->revision;

            return false;
        }

        const auto completed_stamp = acquire(s.stamp),
                   published = acquire(impl_->map.header().published);

        if (!published) {
            if (impl_->available) {
                ++impl_->revision;
            }

            impl_->available = false;

            return false;
        }

        if (completed_stamp == seq * 2 && published == seq) {
            if (deadline && expired(deadline)) {
                if (impl_->available) {
                    ++impl_->revision;
                }

                impl_->available = false;

                return false;
            }

            destination.bgra.swap(impl_->scratch);
            destination.sequence = frame.sequence;
            destination.timestamp_ns = frame.timestamp_ns;
            destination.width = frame.width;
            destination.height = frame.height;
            destination.stride = frame.stride;
            destination.kind = frame.kind;
            impl_->restarted = false;
            impl_->available = true;

            // The previous completed allocation is retained as the next scratch buffer.
            return true;
        }
    }

    return false;
}

std::vector<std::byte> decode_screen_bmp(std::span<const std::byte> bmp) {
    if (bmp.size() < 54 || bmp.size() > pixel_bytes + 4096 || bmp[0] != std::byte{'B'} ||
        bmp[1] != std::byte{'M'}) {
        throw VoyemuError("FRAME_TRANSPORT", "Screen BMP signature/extent");
    }

    auto offset = u32(bmp, 10), dib = u32(bmp, 14), w = u32(bmp, 18);
    auto signed_height = std::int32_t(u32(bmp, 22));
    auto bpp = u16(bmp, 28);

    if (dib != 40 || w != width ||
        (signed_height != std::int32_t(height) && signed_height != -std::int32_t(height)) ||
        u16(bmp, 26) != 1 || (bpp != 24 && bpp != 32) || u32(bmp, 30) != 0) {
        throw VoyemuError("FRAME_TRANSPORT", "Screen BMP geometry/format");
    }

    const std::size_t row_bytes = ((std::size_t(width) * bpp + 31) / 32) * 4;

    if (offset < 54 || offset > 4096 || offset + row_bytes * height != bmp.size()) {
        throw VoyemuError("FRAME_TRANSPORT", "Screen BMP pixel extent");
    }

    std::vector<std::byte> pixels(pixel_bytes);

    for (std::size_t y = 0; y < height; ++y) {
        const auto *src = bmp.data() + offset +
                          (signed_height < 0 ? y : height - 1 - y) * row_bytes;
        auto *dst = pixels.data() + y * stride;

        if (bpp == 32) {
            // Fixed-size words let the Release compiler vectorize this hot Screen path.
            // memcpy tolerates the BMP's unaligned offset54; no uint32 pointer aliasing.
            for (std::size_t x = 0; x < width; ++x) {
                std::array<std::byte, 4> pixel;
                std::memcpy(pixel.data(), src + x * 4, 4);
                pixel[3] = std::byte{255};
                std::memcpy(dst + x * 4, pixel.data(), 4);
            }
        } else {
            for (std::size_t x = 0; x < width; ++x) {
                dst[x * 4] = src[x * 3];
                dst[x * 4 + 1] = src[x * 3 + 1];
                dst[x * 4 + 2] = src[x * 3 + 2];
                dst[x * 4 + 3] = std::byte{255};
            }
        }
    }

    return pixels;
}
} // namespace voyemu::frames

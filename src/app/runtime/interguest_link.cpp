#include "interguest_link.hpp"
#include "error.hpp"
#include "interguest_network.hpp"
#include "ivicast_log.hpp"
#include "os/fs.hpp"
#include "os/held_file.hpp"
#include "os/platform.hpp"
#include "qnx_run_budget.hpp"
#include "someip_gateway.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>
namespace voyemu {
namespace {
constexpr std::uint64_t base = 0x40000000ULL;
struct Page {
    std::uint32_t magic, version, txlen, rxlen, txseq, rxseq, stop, fault, txpackets, rxpackets;
    std::uint64_t utc_epoch;
    std::uint32_t utc_request, utc_ack;
    std::int32_t utc_status;
    std::uint32_t utc_actual;
    unsigned char tx[1536], rx[1536];
    std::uint32_t flush_request, flush_ack;
    std::int32_t flush_status;
    unsigned char padding[948];
};
static_assert(sizeof(Page) == 4096 && offsetof(Page, tx) == 64 && offsetof(Page, rx) == 1600 &&
              offsetof(Page, utc_epoch) == 40 && offsetof(Page, utc_request) == 48 &&
              offsetof(Page, utc_ack) == 52 && offsetof(Page, utc_status) == 56 &&
              offsetof(Page, utc_actual) == 60);
static_assert(offsetof(Page, flush_request) == 3136 && offsetof(Page, flush_ack) == 3140 &&
              offsetof(Page, flush_status) == 3144);

bool frame(std::uint32_t n) {
    return n >= 14 && n <= 1518;
}

static_assert(std::atomic_ref<std::uint32_t>::is_always_lock_free);

std::uint32_t load(const std::uint32_t &v) {
    return std::atomic_ref<std::uint32_t>(const_cast<std::uint32_t &>(v))
            .load(std::memory_order_acquire);
}

void store(std::uint32_t &v, std::uint32_t n) {
    std::atomic_ref<std::uint32_t>(v).store(n, std::memory_order_release);
}
} // namespace
struct InterguestLink::Impl {
    mutable std::mutex mutex;
    InterguestNetwork network;
    std::unique_ptr<SomeipGateway> gateway;
    std::thread worker;
    std::atomic<bool> stopping = false;
    // Passion storage is inside the backing extent, outside the boot-mapped mailbox window.
    std::uint64_t ram_size = 0x200000000ULL, mailbox_end = 0x240000000ULL;
    GuestCounters guest;
    Status state;
    bool network_client = false;
    std::filesystem::path session, ram;
    std::uint64_t ring = 0;
    Page *page = nullptr;
    std::uint32_t txseq = 0, rxseq = 0;
    // Owned session UART of this incarnation, read append-only from a held handle.
    std::filesystem::path serial;
    std::uint64_t serial_cursor = 0;
    std::string serial_line;
    bool serial_discard = false;
    std::unique_ptr<os::HeldFile> ram_file, serial_file;

    bool serial_bound() const {
        return serial_file && serial_file->bound();
    }

    std::int64_t read_serial(char *data, std::size_t size) {
        return serial_file->read_at(serial_cursor, data, size);
    }

    void close_serial() {
        serial_file.reset();
    }

    bool same_serial() {
        const auto size = serial_bound() ? serial_file->current_size() : std::nullopt;

        // The session UART is append-only and grows for as long as the run lasts, so only a size
        // below the read cursor marks a replaced source. HeldFile::current_size already reports
        // none once the handle stops naming the opened file, and a fixed upper bound misreports
        // the ordinary growth of a verbose guest as that replacement.
        return size && *size >= serial_cursor;
    }

    bool same_file() {
        const auto size = bound() ? ram_file->current_size() : std::nullopt;

        return size && *size == ram_size;
    }

    CastPeer peer = CastPeer::tap;
    IviCastMonitor cast{cast_debug_sink()};
    IviCastEvidence last;
    std::chrono::steady_clock::time_point renewed{};
    std::function<void(IviCastEvidence)> notify;

    void publish_cast(bool connected) {
        if (!notify) {
            return;
        }

        if (!connected) {
            cast.lost();
        }

        const auto current = cast.current(state.generation, std::chrono::steady_clock::now());

        if (last != current || (current.request && renewed != cast.heartbeat())) {
            renewed = cast.heartbeat();
            last = current;
            notify(current);
        }
    }

    void release(bool signal) {
        publish_cast(false);
        cast = IviCastMonitor{cast_debug_sink()};
        cast.select(peer);
        release_serial();

        if (page && signal && same_file() && load(page->magic) == 0x54454e51 &&
            load(page->version) == 1) {
            store(page->stop, 1);
        }

        unmap_page();
        ram_file.reset();
        ram.clear();
        guest = {};
        state.ready = false;
        state.utc_expected = state.utc_actual = 0;
        state.utc_status = 0;
        state.utc_complete = false;
        txseq = rxseq = 0;
    }

    bool bound() const {
        return ram_file && ram_file->bound();
    }

    bool read_at(void *data, std::size_t size, std::uint64_t offset) {
        return offset <= ram_size - size &&
               ram_file->read_at(offset, data, size) == static_cast<long long>(size);
    }

    void unmap_page() {
        if (ram_file) {
            ram_file->unmap();
        }

        page = nullptr;
    }

    void map_page(std::uint64_t offset) {
        using Mapping = os::HeldFile::Mapping;

        switch (ram_file->map(offset, 4096)) {
        case Mapping::mapped:
            page = static_cast<Page *>(ram_file->view());

            return;
        case Mapping::granularity:
            throw VoyemuError("INTERGUEST_RAM", "unsupported mapping granularity");
        case Mapping::handle_failed:
            throw VoyemuError("INTERGUEST_RAM", "mapping handle failed");
        case Mapping::view_failed:
            break;
        }

        throw VoyemuError("INTERGUEST_RAM", "page mapping failed");
    }

    void release_serial() {
        close_serial();
        serial.clear();
        serial_cursor = 0;
        serial_line.clear();
        serial_discard = false;
    }

    std::string uart_marker() {
        if (!same_serial()) {
            throw VoyemuError("INTERGUEST_UART", "source incarnation or extent changed");
        }

        std::array<char, 65536> bytes;
        const auto count = read_serial(bytes.data(), bytes.size());

        if (count < 0) {
            throw VoyemuError("INTERGUEST_UART", "read failed");
        }

        serial_cursor += static_cast<std::uint64_t>(count);
        std::string found;

        for (std::int64_t i = 0; i < count; ++i) {
            const char c = bytes[std::size_t(i)];

            if (c == '\n') {
                if (!page && !serial_discard && serial_line.starts_with("QNET READY ")) {
                    if (!found.empty()) {
                        throw VoyemuError("INTERGUEST_UART", "repeated relay announcement");
                    }

                    found = serial_line;
                }

                if (notify && !serial_discard) {
                    cast.announce(serial_line);
                }

                serial_line.clear();
                serial_discard = false;
            } else if (!serial_discard) {
                if (serial_line.size() == 256) {
                    if (!page && serial_line.starts_with("QNET READY ")) {
                        throw VoyemuError("INTERGUEST_UART", "announcement byte bound");
                    }

                    serial_line.clear();
                    serial_discard = true;
                } else {
                    serial_line.push_back(c);
                }
            }
        }

        if (!same_serial()) {
            throw VoyemuError("INTERGUEST_UART", "source incarnation or extent changed");
        }

        return found;
    }

    void discover() {
        if (!same_file()) {
            throw VoyemuError("INTERGUEST_RAM", "RAM incarnation changed");
        }

        std::string line;

        if (serial_bound()) {
            line = uart_marker();

            if (line.empty()) {
                return;
            }
        } else {
            std::array<std::uint32_t, 8> before{}, after{};

            if (!read_at(before.data(), 32, ring - base)) {
                return;
            }

            if (before[0] != 0xbeefeeee) {
                return;
            }

            const auto capacity = before[1], cursor = before[2];

            if (capacity != 16352 || cursor >= capacity) {
                throw VoyemuError("INTERGUEST_RING", "invalid qinggan09 ring");
            }

            std::string text(capacity, '\0');

            if (!read_at(text.data(), capacity, ring - base + 32)) {
                return;
            }

            if (!read_at(after.data(), 32, ring - base) || before != after) {
                return;
            }

            text = text.substr(cursor) + text.substr(0, cursor);
            const auto at = text.rfind("QNET READY pid=");

            if (at == std::string::npos) {
                return;
            }

            const auto end = text.find('\n', at);

            if (end == std::string::npos || end - at > 140) {
                return;
            }

            line = text.substr(at, end - at);
        }

        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        unsigned pid = 0;
        unsigned long long physical = 0;
        constexpr std::string_view prefix = "QNET READY pid=", middle = " paddr=0x",
                                   suffix = " length=4096 version=1";
        const auto parsed = [&] {
            if (!line.starts_with(prefix)) {
                return false;
            }

            const char *end = line.data() + line.size();
            const auto decimal = std::from_chars(line.data() + prefix.size(), end, pid);

            if (decimal.ec != std::errc{} ||
                !std::string_view(decimal.ptr, end).starts_with(middle)) {
                return false;
            }

            const auto hex = std::from_chars(decimal.ptr + middle.size(), end, physical, 16);

            return hex.ec == std::errc{} && std::string_view(hex.ptr, end) == suffix;
        };

        if (!parsed() || pid == 0 || physical < base || physical > mailbox_end - 4096 ||
            (physical & 4095)) {
            throw VoyemuError("INTERGUEST_RING", "malformed relay announcement");
        }

        map_page(physical - base);

        if (load(page->magic) != 0x54454e51 || load(page->version) != 1 || load(page->stop) ||
            load(page->fault)) {
            unmap_page();
            throw VoyemuError("INTERGUEST_PAGE", "relay header invalid");
        }

        if (load(page->flush_request) || load(page->flush_ack)) {
            throw VoyemuError("INTERGUEST_FLUSH", "mailbox is not fresh");
        }

        if (load(page->utc_request) || load(page->utc_ack)) {
            throw VoyemuError("INTERGUEST_UTC", "mailbox is not fresh");
        }

        if (!same_file()) {
            throw VoyemuError("INTERGUEST_RAM", "RAM incarnation changed");
        }

        if (serial_bound() && !same_serial()) {
            throw VoyemuError("INTERGUEST_UART", "source incarnation or extent changed");
        }

        const auto epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count();

        if (epoch < 946684800LL || epoch >= 4102444800LL) {
            throw VoyemuError("INTERGUEST_UTC", "host epoch outside supported range");
        }

        state.utc_expected = static_cast<std::uint64_t>(epoch);
        page->utc_epoch = state.utc_expected;
        store(page->utc_request, 1);
        state.ready = true;
    }

    void run() {
        try {
            while (!stopping) {
                {
                    std::lock_guard lock(mutex);

                    if (bound()) {
                        if (serial_bound() && !same_serial()) {
                            throw VoyemuError("INTERGUEST_UART",
                                              "source incarnation or extent changed");
                        }

                        if (!same_file()) {
                            throw VoyemuError("INTERGUEST_RAM", "RAM incarnation changed");
                        }

                        if (!page) {
                            discover();
                        }
                    }

                    try {
                        if (!network.status().connected) {
                            if (network_client ? network.connect(1) : network.accept(1)) {
                                ++state.reconnects;
                            }
                        }

                        if (page) {
                            if (load(page->magic) != 0x54454e51 || load(page->version) != 1 ||
                                load(page->fault) || load(page->stop)) {
                                throw VoyemuError("INTERGUEST_PAGE", "relay stopped or invalid");
                            }

                            if (!state.utc_complete) {
                                const auto ack = load(page->utc_ack);

                                if (ack) {
                                    if (ack != 1) {
                                        throw VoyemuError("INTERGUEST_UTC",
                                                          "invalid acknowledgement");
                                    }

                                    state.utc_actual = page->utc_actual;
                                    state.utc_status = page->utc_status;
                                    state.utc_complete = true;

                                    if (state.utc_status || state.utc_actual < state.utc_expected ||
                                        state.utc_actual > state.utc_expected + 2) {
                                        throw VoyemuError("INTERGUEST_UTC",
                                                          "clock set/readback failed");
                                    }
                                }
                            }

                            const auto tx = load(page->txlen), rx = load(page->rxlen);

                            if ((tx && !frame(tx)) || (rx && !frame(rx))) {
                                throw VoyemuError("INTERGUEST_PAGE", "invalid frame extent");
                            }

                            const auto now = std::chrono::steady_clock::now();

                            if (notify && serial_bound()) {
                                if (serial_file->current_size().value_or(0) > serial_cursor) {
                                    (void)uart_marker();
                                }

                                cast.sample(
                                        [&](auto physical, auto &words) {
                                            return read_at(words.data(), sizeof(words),
                                                           physical - base);
                                        },
                                        now);
                                publish_cast(network.status().connected);
                            }

                            if ((network.status().connected || gateway) && tx) {
                                const auto seq = load(page->txseq);
                                const auto next = txseq == 0xffffffffU ? 1U : txseq + 1U;

                                if (!seq || (txseq && seq != next)) {
                                    throw VoyemuError("INTERGUEST_PAGE", "repeated TX sequence");
                                }

                                const std::span<const std::uint8_t> frame(page->tx, tx);
                                // Unicast to the gateway stays local; everything else also
                                // reaches Android.
                                const bool local = gateway && std::equal(SomeipGateway::mac.begin(),
                                                                         SomeipGateway::mac.end(),
                                                                         frame.begin());

                                if (gateway) {
                                    gateway->receive(frame, now);
                                }

                                if (network.status().connected && !local) {
                                    if (notify) {
                                        cast.ethernet(frame, true, now);
                                    }

                                    network.send(frame, 10);
                                }

                                txseq = seq;
                                store(page->txlen, 0);
                                ++state.sent;
                            }

                            std::vector<std::uint8_t> bytes;

                            if (!rx && gateway && gateway->next(bytes, now)) {
                                // Android runs its own SOME/IP clients on the same VLANs, so it
                                // sees the gateway's frames too.
                                if (network.status().connected) {
                                    network.send(bytes, 10);
                                }

                                std::memcpy(page->rx, bytes.data(), bytes.size());

                                if (++rxseq == 0) {
                                    ++rxseq;
                                }

                                store(page->rxseq, rxseq);
                                store(page->rxlen, static_cast<std::uint32_t>(bytes.size()));
                                ++state.received;
                            } else if (network.status().connected && !rx) {
                                if (network.receive(bytes, 1)) {
                                    if (!frame(static_cast<std::uint32_t>(bytes.size()))) {
                                        throw VoyemuError("INTERGUEST_PAGE",
                                                          "oversized peer frame");
                                    }

                                    if (gateway) {
                                        gateway->receive(bytes, now);
                                    }
                                }

                                // Unicast from Android to the gateway stays local.
                                if (!bytes.empty() &&
                                    !(gateway &&
                                      std::equal(SomeipGateway::mac.begin(),
                                                 SomeipGateway::mac.end(), bytes.begin()))) {
                                    if (notify) {
                                        cast.ethernet(bytes, false, now);
                                    }

                                    std::memcpy(page->rx, bytes.data(), bytes.size());

                                    if (++rxseq == 0) {
                                        ++rxseq;
                                    }

                                    store(page->rxseq, rxseq);
                                    store(page->rxlen, static_cast<std::uint32_t>(bytes.size()));
                                    ++state.received;
                                }
                            }

                            // A guest reset can invalidate the page while the network poll is
                            // pending. Publish TAP completions only after validating their sampled
                            // mailbox header.
                            const GuestCounters observed{load(page->txpackets),
                                                         load(page->rxpackets)};

                            if (load(page->magic) != 0x54454e51 || load(page->version) != 1 ||
                                load(page->fault) || load(page->stop)) {
                                throw VoyemuError("INTERGUEST_PAGE", "relay stopped or invalid");
                            }

                            guest = observed;
                        }
                    } catch (const std::runtime_error &e) {
                        publish_cast(false);
                        const std::string fault = e.what();

                        if (!fault.starts_with("INTERGUEST_SOCKET:") &&
                            !fault.starts_with("INTERGUEST_TIMEOUT:") &&
                            !fault.starts_with("INTERGUEST_FRAME:")) {
                            throw;
                        }
                    }

                    state.connected = network.status().connected;
                    publish_cast(state.connected && state.ready && page);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        } catch (const std::exception &e) {
            std::lock_guard lock(mutex);
            state.fault = e.what();
            publish_cast(false);
            state.ready = false;
            guest = {};
        } catch (...) {
            std::lock_guard lock(mutex);
            state.fault = "INTERGUEST_THREAD: unknown failure";
            publish_cast(false);
            state.ready = false;
            guest = {};
        }
    }
};

InterguestLink::InterguestLink() : impl_(std::make_unique<Impl>()) {}

InterguestLink::~InterguestLink() {
    stop();
}

unsigned InterguestLink::start(const std::filesystem::path &session, const std::string &token,
                               bool native_diagnostic) {
    std::lock_guard lock(impl_->mutex);

    if (impl_->worker.joinable()) {
        throw VoyemuError("INTERGUEST_STATE", "already started");
    }

    if (token.size() != 32 ||
        !std::all_of(token.begin(), token.end(),
                     [](char c) {
                         return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                     }) ||
        session.filename() != token || !std::filesystem::is_directory(session) ||
        std::filesystem::is_symlink(session)) {
        throw VoyemuError("INTERGUEST_OWNER", "owned session token required");
    }

    if (!os::sealed_to_user(session)) {
        throw VoyemuError("INTERGUEST_OWNER", "unsafe session directory");
    }

    impl_->session = std::filesystem::canonical(session);
    impl_->state = {};
    // Windows connects to the listener of the engine unless a native diagnostic engine connects.
    impl_->network_client = os::host_windows && !native_diagnostic;
    impl_->state.port = impl_->network_client ? impl_->network.start_client()
                                              : impl_->network.start();
    impl_->stopping = false;
    try {
        impl_->worker = std::thread([this] {
            impl_->run();
        });
    } catch (...) {
        impl_->network.stop();
        throw;
    }

    return impl_->state.port;
}

void InterguestLink::bind_ram(const std::filesystem::path &ram, std::uint64_t ring,
                              const std::filesystem::path &serial, RamGeometry geometry) {
    std::lock_guard lock(impl_->mutex);

    if (!impl_->worker.joinable() || !impl_->state.fault.empty()) {
        throw VoyemuError("INTERGUEST_STATE", "inactive bridge");
    }

    if (geometry != RamGeometry::free8g && geometry != RamGeometry::passion) {
        throw VoyemuError("INTERGUEST_RAM", "unsupported geometry");
    }

    const bool passion = geometry == RamGeometry::passion;

    if (passion && serial.empty()) {
        throw VoyemuError("INTERGUEST_UART", "Passion requires owned UART discovery");
    }

    const std::uint64_t ram_size = passion ? (11713ULL << 20) : 0x200000000ULL;
    const std::uint64_t mailbox_end = passion ? 0x180000000ULL : 0x240000000ULL;

    if (ring != 0x50010000) {
        throw VoyemuError("INTERGUEST_RING", "unsupported qinggan09 ring");
    }

    const auto path = std::filesystem::weakly_canonical(ram);
    auto relative = path.lexically_relative(impl_->session);

    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
        std::filesystem::is_symlink(ram)) {
        throw VoyemuError("INTERGUEST_OWNER", "RAM outside session");
    }

    // Windows takes the RAM only at its exact canonical session path.
    if (os::host_windows && (path != ram || path.filename() != "qnx-ram.bin")) {
        throw VoyemuError("INTERGUEST_OWNER", "exact canonical RAM path required");
    }

    for (const auto &at : os::ancestors(path)) {
        if (os::reparse_point(at)) {
            throw VoyemuError("INTERGUEST_OWNER", "reparse RAM path rejected");
        }
    }

    auto file = std::make_unique<os::HeldFile>();
    const auto opening = file->open(path, true);

    if (opening == os::HeldFile::Opening::open_failed) {
        throw VoyemuError("INTERGUEST_RAM", "cannot open owned RAM");
    }

    if (opening != os::HeldFile::Opening::opened || file->current_size() != ram_size) {
        throw VoyemuError("INTERGUEST_OWNER", "invalid RAM identity");
    }

    std::unique_ptr<os::HeldFile> serial_file;

    if (!serial.empty()) {
        if (path.filename() != "qnx-ram.bin" || serial != impl_->session / "qnx-serial.log") {
            throw VoyemuError("INTERGUEST_UART", "exact session UART path required");
        }

        serial_file = std::make_unique<os::HeldFile>();
        const auto size = serial_file->open(serial, false) == os::HeldFile::Opening::opened
                                  ? serial_file->current_size()
                                  : std::nullopt;

        // The path above is already the exact session UART and HeldFile holds it open, so the
        // size is not a bound: a session that has been running for a while arrives with a log
        // far past any fixed limit and is still the owned source.
        if (!size) {
            throw VoyemuError("INTERGUEST_UART", "invalid owned UART");
        }
    }

    impl_->release(false);
    impl_->ram_size = ram_size;
    impl_->mailbox_end = mailbox_end;
    impl_->ram_file = std::move(file);
    impl_->ram = path;
    impl_->ring = ring;
    impl_->serial_file = std::move(serial_file);
    impl_->serial = serial;
    ++impl_->state.generation;
}

void InterguestLink::flush(int timeout_ms) {
    if (timeout_ms < 0 ||
        timeout_ms >
                qnx_guest_deadline(host_qnx_engine, std::chrono::milliseconds(30000)).count()) {
        throw VoyemuError("INTERGUEST_FLUSH", "invalid deadline");
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::uint64_t generation = 0;
    std::uint32_t sequence = 0;
    // After publication the guest may already sync and remount, so failure is not "not started".
    const auto fail = [&](const char *reason) {
        throw VoyemuError(sequence ? "INTERGUEST_FLUSH_UNKNOWN" : "INTERGUEST_FLUSH", reason);
    };

    for (;;) {
        {
            std::lock_guard lock(impl_->mutex);

            if (!impl_->state.fault.empty() || !impl_->page || !impl_->state.ready ||
                !impl_->same_file()) {
                fail("owned relay unavailable");
            }

            if (!generation) {
                generation = impl_->state.generation;
            }

            if (generation != impl_->state.generation) {
                fail("RAM generation changed");
            }

            auto *page = impl_->page;

            if (load(page->magic) != 0x54454e51 || load(page->version) != 1 || load(page->stop) ||
                load(page->fault)) {
                fail("invalid relay");
            }

            if (!sequence) {
                const auto previous = load(page->flush_request);

                if (previous == 0xffffffffU || load(page->flush_ack) > previous) {
                    fail("invalid sequence");
                }

                sequence = previous + 1;
                store(page->flush_request, sequence);
            }

            const auto ack = load(page->flush_ack);

            if (ack > sequence) {
                fail("invalid acknowledgement");
            }

            if (ack == sequence) {
                // The guest names the storage that it could not remount read-only.
                if (const auto status = page->flush_status; status) {
                    fail(status == -2   ? "guest could not remount /var read-only"
                         : status == -3 ? "guest could not remount / read-only"
                                        : "guest quiesce failed");
                }

                return;
            }
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            fail("guest sync deadline");
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void InterguestLink::clear_ram() {
    // A guest terminal page can end the worker before Session observes QEMU exit.
    // Join before taking its mutex; keep the Android transport and peer owner intact.
    const bool started = impl_->worker.joinable();

    impl_->stopping = true;

    if (started) {
        impl_->worker.join();
    }

    std::lock_guard lock(impl_->mutex);
    impl_->release(false);
    ++impl_->state.generation;
    const auto &fault = impl_->state.fault;
    const bool ram_fault =
            fault.starts_with("INTERGUEST_RAM:") || fault.starts_with("INTERGUEST_UART:") ||
            fault.starts_with("INTERGUEST_RING:") || fault.starts_with("INTERGUEST_PAGE:") ||
            fault.starts_with("INTERGUEST_UTC:") || fault.starts_with("INTERGUEST_FLUSH:");

    // Transport ownership and unexpected worker failures remain fatal for this session.
    if (!started || (!fault.empty() && !ram_fault)) {
        return;
    }

    impl_->state.fault.clear();
    impl_->stopping = false;
    try {
        impl_->worker = std::thread([this] {
            impl_->run();
        });
    } catch (...) {
        impl_->state.fault = "INTERGUEST_THREAD: restart failed";
        throw;
    }
}

InterguestLink::GuestCounters InterguestLink::guest_counters() const {
    std::lock_guard lock(impl_->mutex);

    return impl_->guest;
}

InterguestLink::Status InterguestLink::status() const {
    std::lock_guard lock(impl_->mutex);

    return impl_->state;
}

void InterguestLink::attach_gateway(const Json &contract) {
    auto gateway = std::make_unique<SomeipGateway>(someip_contract(contract));
    std::lock_guard lock(impl_->mutex);

    impl_->gateway = std::move(gateway);
}

unsigned InterguestLink::apply_vehicle_state(const Json &state) {
    std::lock_guard lock(impl_->mutex);

    if (!impl_->gateway) {
        throw VoyemuError("INTERGUEST_GATEWAY", "no vehicle gateway attached");
    }

    return impl_->gateway->apply(state);
}

void InterguestLink::watch_navigation(std::function<void(IviCastEvidence)> notify, CastPeer peer) {
    std::lock_guard lock(impl_->mutex);

    impl_->publish_cast(false);
    impl_->peer = peer;
    impl_->cast.select(peer);
    impl_->notify = std::move(notify);
}

void InterguestLink::bind_android(std::uint64_t pid) {
    std::lock_guard lock(impl_->mutex);

    impl_->network.bind_peer(pid);
}

void InterguestLink::check() const {
    const auto s = status();

    if (!s.fault.empty()) {
        throw std::runtime_error(s.fault);
    }
}

// publish_cast calls the watcher only after its own engagement check, so no callback escapes stop.
// NOLINTNEXTLINE(bugprone-exception-escape)
void InterguestLink::stop() noexcept {
    impl_->stopping = true;

    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }

    std::lock_guard lock(impl_->mutex);
    impl_->network.stop();
    impl_->release(true);
    impl_->state.port = 0;
    impl_->state.connected = false;
}
} // namespace voyemu

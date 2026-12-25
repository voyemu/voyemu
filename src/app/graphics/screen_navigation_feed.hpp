#pragma once
#include "navigation_transport.hpp"
#include "screen_navigation.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace voyemu::graphics {
// Reader end of the host navigation transport inside one _graphics worker.
// Every poll applies the newest record: a changed identity installs a fresh
// measured show, a revoke or a rejected record returns the screen to the stock
// instruments, and no composed frame survives the loss. The transport carries
// nothing the producer did not measure; the worker options still fence the
// session, the generation and this worker's own Screen identity.
class ScreenNavigationFeed {
public:
    struct Update {
        // The previous show retired; the instruments own the screen again.
        bool revoked = false;
        // A newly measured binding to install through Backend::set_screen_navigation.
        std::optional<ScreenNavigation> show;
        // A fresh frame entered the source of the installed show.
        bool frame = false;
    };

    explicit ScreenNavigationFeed(std::filesystem::path backing) : reader_(std::move(backing)) {}

    // One poll per worker loop iteration, on the worker thread. Transport
    // identity errors propagate: the backing belongs to this session alone.
    Update poll() {
        Update update;
        const auto latest = reader_.latest();

        if (!latest || latest->revoked) {
            if (!latest) {
                return {};
            }

            retire();
            update.revoked = true;

            return update;
        }

        if (latest->binding) {
            retire();
            const media::NavigationBinding &binding = *latest->binding;

            if (!source_->bind(binding)) {
                retire();
                update.revoked = true;

                return update;
            }

            producer_clock_ = binding.producer_clock;
            ScreenNavigation show;
            show.source = source_;
            show.key = binding.key;
            show.geometry = binding.geometry;
            show.region = {
                    binding.region.x, binding.region.y, binding.region.width, binding.region.height,
                    binding.region.alpha == media::ScreenAlpha::straight ? ScreenStraight
                                                                         : ScreenPremultiplied};
            show.isolated_instrument_surface = binding.isolated_instrument_surface;
            show.verified_screen_alpha = binding.verified_screen_alpha;
            // Only the last producer sample scores the source freshness; the
            // worker never samples the Android clock itself.
            show.producer_now_ns = [this](std::string_view domain) -> std::uint64_t {
                return domain == producer_clock_ ? reader_.producer_sample() : 0;
            };
            update.show = std::move(show);
        }

        if (latest->frame && source_) {
            if (!source_->offer(*latest->frame, latest->producer_now, media::ReadClock::now())) {
                retire();
                update.show.reset();
                update.frame = false;
                update.revoked = true;

                return update;
            }

            update.frame = true;
        }

        return update;
    }

private:
    void retire() {
        source_->clear();
        producer_clock_.clear();
        source_ = std::make_shared<media::NavigationSource>();
    }

    navi::Reader reader_;
    std::shared_ptr<media::NavigationSource> source_ = std::make_shared<media::NavigationSource>();
    std::string producer_clock_;
};
} // namespace voyemu::graphics

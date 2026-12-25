#pragma once
#include "../../guest/qnx/screen_navigation.h"
#include "navigation_source.hpp"
#include <memory>

namespace voyemu::graphics {
// One measured U + Q association per show. The worker must replace this on a
// mode/owner change and clear the source on any loss of NAV/IVICAST. No default
// channel, alpha model, rectangle or clock. The sampler must not block on RPC.
struct ScreenNavigation {
    std::shared_ptr<media::NavigationSource> source;
    media::NavigationKey key;
    media::NavigationGeometry geometry;
    ScreenRegion region{};
    bool isolated_instrument_surface{}, verified_screen_alpha{};
    std::function<std::uint64_t(std::string_view)> producer_now_ns;
};
static_assert(sizeof(ScreenPullReply) == 48);
} // namespace voyemu::graphics

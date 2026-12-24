#pragma once
#include "error.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace voyemu {
// Index of an adapter in the registry. The registry holds one element per profile-qnx.json that
// declares a hardware_adapter; qnx_adapter_registry.cmake generates it from the adapter facts of
// those profiles, so the launcher names no firmware. Code takes the element as a parameter and
// reads the facts of the pinned OEM build from it.
enum class QnxGuestAdapter : std::size_t {
};

enum class QnxGuestPlatform {
    qinggan09,
    qinggan11,
    passion
};

struct QnxAdapterSpec {
    QnxGuestAdapter adapter;
    // hardware_adapter of profile-qnx.json and of the machine metadata this launcher writes.
    std::string_view name;
    // Key of the module set of the adapter in qnxGuestModules of toolchain.json and prefix of its
    // release assets. The set follows the guest recipe, not the adapter: adapters whose guests are
    // built from the same sources and definitions share one published set.
    std::string_view modules;
    QnxGuestPlatform platform;
    // Pinned OEM host image: hyp_la.img, or mifs_hyp_la.img on Passion.
    std::string_view hyp_sha256;
    std::uint64_t hyp_bytes;
    // The facts below describe a qinggan11 OEM build and are zero or empty elsewhere.
    // Header word at 0x3024: end of the host LZO stream, counted from 0x3000.
    std::uint32_t host_stream_end;
    // Startup word at 0x32d9c that the build is checked against; 0 when it has no such check.
    std::uint32_t startup_fdt_size;
    // ImageFS bytes at the start of ifs2_la.img.
    std::uint32_t imagefs_extent;
    // OEM theme scene library and theme manager sizes in system_la.img.
    std::uint64_t theme_scene_bytes, theme_manager_bytes;
    // Bytes 201 and 257 of devb-ram, inside the p_paddr of its two PT_LOAD segments; {0, 0} when
    // the build does not check them.
    std::array<std::uint8_t, 2> ram_driver_paddr;
    // Fields of the qinggan11 catalogue that the guest projects; 0 for none.
    unsigned mcu_projected_fields;
    // Whether the OEM MCU engine reports settings back to the guest.
    bool mcu_settings_feedback;
    // Named MCU field layout in src/guest/qnx, which the launcher embeds
    // (src/app/project_files.cmake) so that preparation checks it against initial_native_state
    // before the guest build and the MCU delivery of a session reads it, and the OEM parser and
    // engine of the build that the layout lists among its sources. Empty for none.
    std::string_view mcu_layout_file, mcu_parser_sha256, mcu_engine_sha256;
    // Whether the guest relays a theme through the two original OEM setting requests, sets the
    // skin through them and reports the requested theme and skin getters in its theme receipt.
    bool theme_original_setters;
    // Whether the OEM build opens its cluster HMI to the guest through an HMIG surface section of
    // the pinned system image and exports the video input of the cluster navigation to it; the
    // preparation reads the section and wires the runtime of the guest to that one input.
    bool hmi_navigation;
    // Scene comparator sites; the manager sites are the same across the checked builds.
    std::array<unsigned, 4> theme_scene_offsets;
    // Optional exact ELF checks in addition to the original system image and comparator checks.
    std::string_view theme_scene_sha256, theme_manager_sha256;
};

extern const std::span<const QnxAdapterSpec> qnx_adapter_registry;

inline const QnxAdapterSpec &qnx_adapter(QnxGuestAdapter adapter) {
    const auto index = static_cast<std::size_t>(adapter);

    if (index >= qnx_adapter_registry.size()) {
        throw VoyemuError("QNX_GUEST_ADAPTER", "unknown guest adapter");
    }

    return qnx_adapter_registry[index];
}

// The only adapter of a platform whose code serves a single OEM build, such as the Passion host
// image adapter; QNX_GUEST_ADAPTER unless exactly one profile declares an adapter of the platform.
inline const QnxAdapterSpec &qnx_platform_adapter(QnxGuestPlatform platform) {
    const QnxAdapterSpec *found = nullptr;

    for (const auto &spec : qnx_adapter_registry) {
        if (spec.platform == platform) {
            if (found != nullptr) {
                throw VoyemuError("QNX_GUEST_ADAPTER", "several adapters of one platform");
            }

            found = &spec;
        }
    }

    if (found == nullptr) {
        throw VoyemuError("QNX_GUEST_ADAPTER", "no adapter of the platform");
    }

    return *found;
}

// The registry entry of a current hardware_adapter string of profile-qnx.json.
inline const QnxAdapterSpec &qnx_adapter(std::string_view name) {
    for (const auto &spec : qnx_adapter_registry) {
        if (spec.name == name) {
            return spec;
        }
    }

    throw VoyemuError("QNX_GUEST_ADAPTER", "unknown guest adapter");
}

// The registry entry that a hardware_adapter string of machine metadata names. Nullptr for any
// other string, such as the ids that launchers up to beta6 recorded: the reader refuses the
// metadata before any guest starts.
inline const QnxAdapterSpec *qnx_recorded_adapter(std::string_view name) noexcept {
    for (const auto &spec : qnx_adapter_registry) {
        if (spec.name == name) {
            return &spec;
        }
    }

    return nullptr;
}
} // namespace voyemu

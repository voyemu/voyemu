#pragma once
#include "model.hpp"
#include "qnx_adapter.hpp"
#include <array>
namespace voyemu {
struct QnxQinggan11Original {
    const char *file;
    std::uint64_t bytes;
    const char *sha256;
};

// Pinned QNX originals of each qinggan11 OEM build; the adapter registry binds a table to its
// adapter by the host image hyp_la.img, the first entry.
inline constexpr std::array qnx_qinggan11_original_tables{
        std::array{QnxQinggan11Original{
                           "hyp_la.img", 7340032,
                           "a476a1e3d3aaa51d855d2d91c412a962efb6ef1e3e63540ec739779d35ce3ce8"},
                   QnxQinggan11Original{
                           "ifs2_la.img", 268435456,
                           "0e5598e15589c7816af65e2ee7257e240f62651fc142bf94129e08a1ce27c1c2"},
                   QnxQinggan11Original{
                           "system_la.img", 1073741824,
                           "4e611fab0db36483422a8ce9face07b5848085a21a974e35c4efa20adc812188"}},
        std::array{QnxQinggan11Original{
                           "hyp_la.img", 7340032,
                           "dbb3bc2c6f9b0308e38627cf6a3e3b6757ba98c4f5413334526c26d812ab08f0"},
                   QnxQinggan11Original{
                           "ifs2_la.img", 268435456,
                           "fe181358fb9f827bc9df2d63e7ba0fad4f5fb0264b3bfa43f9fa6d0b47bc3ad7"},
                   QnxQinggan11Original{
                           "system_la.img", 1073741824,
                           "f93893afd4dccea26099b11fa84a1c03684d9f4279eeca55d8852b71315837e1"}},
        std::array{QnxQinggan11Original{
                           "hyp_la.img", 7340032,
                           "b37166b9757fe89eb3def6d7b07ddbb6e31ee4dfadb0c4958da74e2b0ed536df"},
                   QnxQinggan11Original{
                           "ifs2_la.img", 268435456,
                           "07ac0aa43284ab9146ed28aca80fdeb342c37039756037c58549aed8f838ba1d"},
                   QnxQinggan11Original{
                           "system_la.img", 1073741824,
                           "7bd1d70893b89c56304b3c646edd6f155f66c9353e75a46fff9292ef21f51054"}},
        std::array{QnxQinggan11Original{
                           "hyp_la.img", 7340032,
                           "452d6e92823a2cb3de3eb9b0149f896ef8a30c5c10a12fd05fa08a272cbb7746"},
                   QnxQinggan11Original{
                           "ifs2_la.img", 268435456,
                           "a8857ad6d97831598fb2cb505a9d966fe94be7c6b5aa85a0af716de09cf4da2d"},
                   QnxQinggan11Original{
                           "system_la.img", 1073741824,
                           "4f875d1dab4794eb895f8e4460b969ee6ccefc16f779b7cf0868c90cab56c1eb"}}};

// The pinned originals of a qinggan11 adapter: the table whose host image is the one of its
// registry entry.
inline const std::array<QnxQinggan11Original, 3> &
qnx_qinggan11_adapter_originals(QnxGuestAdapter adapter) {
    const auto hyp = qnx_adapter(adapter).hyp_sha256;

    for (const auto &table : qnx_qinggan11_original_tables) {
        if (hyp == table[0].sha256) {
            return table;
        }
    }

    throw VoyemuError("QNX_GUEST_ADAPTER", "adapter has no qinggan11 originals");
}

// Whether profile-qnx.json originals declare exactly the pinned originals of the adapter.
inline bool qnx_qinggan11_adapter_originals_match(QnxGuestAdapter adapter, const Json &originals) {
    const auto &pins = qnx_qinggan11_adapter_originals(adapter);

    if (!originals.is_object() || originals.size() != pins.size()) {
        return false;
    }

    for (const auto &pin : pins) {
        if (!originals.contains(pin.file)) {
            return false;
        }

        const auto &value = originals.at(pin.file);

        if (!value.is_object() || value.value("file", std::string{}) != pin.file ||
            value.value("sha256", std::string{}) != pin.sha256 || !value.contains("bytes") ||
            !value.at("bytes").is_number_unsigned() ||
            value.at("bytes").get<std::uint64_t>() != pin.bytes) {
            return false;
        }
    }

    return true;
}

// Whether profile-qnx.json originals declare exactly the pinned originals of a qinggan11 adapter.
inline bool qnx_qinggan11_pinned_originals(const Json &originals) {
    for (const auto &spec : qnx_adapter_registry) {
        if (spec.platform == QnxGuestPlatform::qinggan11 &&
            qnx_qinggan11_adapter_originals_match(spec.adapter, originals)) {
            return true;
        }
    }

    return false;
}

// OEM file guards and patches of a qinggan11 adapter; the registry holds its sizes and addresses.
void validate_qnx_qinggan11_ram_driver(QnxGuestAdapter adapter, std::string_view driver);
std::string prepare_qnx_qinggan11_theme_scene(QnxGuestAdapter adapter, std::string_view original);
std::string prepare_qnx_qinggan11_theme_manager(QnxGuestAdapter adapter, std::string_view original);
std::string prepare_qnx_qinggan11_runtime(std::string_view owned_runtime,
                                          std::string_view padded_observer_sha256);
// The OEM cold startup of the Free A11 cluster on top of a prepared runtime: QNX userdata from
// the persistent stage, the settings, HMI and theme manager readiness gates before the graphics
// processes, the OEM environment of the graphics processes and the units that the OEM boot list
// of the image enables.
std::string prepare_qnx_qinggan11_startup(std::string_view prepared_runtime,
                                          std::string_view persistent_runtime);
std::string prepare_qnx_qinggan11_display_config(std::string_view original_display,
                                                 std::string_view owned_configuration);
} // namespace voyemu

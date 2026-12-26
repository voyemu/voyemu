#pragma once
#include "capture_png.hpp"
#include "error.hpp"
#include "model.hpp"
#include "process.hpp"
#include "qnx_mcu_projection.hpp"
#include <chrono>
#include <cstddef>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>
namespace voyemu {
inline constexpr std::uint64_t qnx_acceptance_disk_reserve = 8ULL << 30;
unsigned qnx_acceptance_qmp_port(const Json &request);

inline bool qnx_acceptance_disk_reserve_available(std::uint64_t available) {
    return available >= qnx_acceptance_disk_reserve;
}

inline std::uint64_t qnx_acceptance_disk_required(const std::vector<std::uint64_t> &copies,
                                                  unsigned memory_mib = 8192) {
    // Full ephemeral RAM, planned ancillary allowance, and remaining operational reserve.
    if (memory_mib != 8192 && memory_mib != 11713) {
        throw VoyemuError("QNX_PACKAGE_ACCEPTANCE", "unsupported guest RAM extent");
    }

    std::uint64_t required = (std::uint64_t(memory_mib) << 20) + (1ULL << 30) +
                             qnx_acceptance_disk_reserve;

    for (const auto bytes : copies) {
        if (bytes > std::numeric_limits<std::uint64_t>::max() - required) {
            throw VoyemuError("QNX_PACKAGE_ACCEPTANCE", "disk budget overflow");
        }

        required += bytes;
    }

    return required;
}

inline void qnx_acceptance_require_disk(std::uint64_t available,
                                        const std::vector<std::uint64_t> &copies,
                                        unsigned memory_mib = 8192) {
    if (available < qnx_acceptance_disk_required(copies, memory_mib)) {
        throw VoyemuError(
                "QNX_PACKAGE_ACCEPTANCE",
                "image copies, full guest RAM, ancillary allowance and operational reserve required");
    }
}

inline bool qnx_native_frame_nonblank(std::span<const std::byte> data, std::size_t width,
                                      std::size_t height) {
    if (!width || !height || width > 1920 || height > 720 || data.size() != width * height * 4) {
        return false;
    }

    // Sparse OEM dashboards are legitimate. Reject blank/flat/logo frames, not dark backgrounds.
    std::size_t bright = 0, minx = width, miny = height, maxx = 0, maxy = 0, colors = 0;
    unsigned palette[8]{};

    for (std::size_t p = 0; p < width * height; ++p) {
        const auto i = p * 4;
        const unsigned b = std::to_integer<unsigned char>(data[i]),
                       g = std::to_integer<unsigned char>(data[i + 1]),
                       r = std::to_integer<unsigned char>(data[i + 2]);

        if (b <= 64 && g <= 64 && r <= 64) {
            continue;
        }

        ++bright;
        const auto x = p % width, y = p / width;

        if (x < minx) {
            minx = x;
        }

        if (x > maxx) {
            maxx = x;
        }

        if (y < miny) {
            miny = y;
        }

        if (y > maxy) {
            maxy = y;
        }

        if (colors < 8) {
            const unsigned c = b | (g << 8) | (r << 16);
            bool have = false;

            for (std::size_t n = 0; n < colors; ++n) {
                if (palette[n] == c) {
                    have = true;
                }
            }

            if (!have) {
                palette[colors++] = c;
            }
        }
    }

    return bright >= 500 && colors >= 8 && maxx >= minx && maxy >= miny &&
           maxx - minx >= width / 2 && maxy - miny >= height / 3;
}

inline bool qnx_composed_screen_owner(const Json &owner) {
    return owner.contains("screen_stream") && owner.at("screen_stream") == true;
}

inline bool qnx_acceptance_frame_owner(QnxGuestPlatform platform, const Json &owner,
                                       Json &stable_owner) {
    // qinggan09 also supports the unsequenced OEM telltale BMP. The source-capture runtimes
    // require the verified, sequenced readback of the composed display.
    if (platform == QnxGuestPlatform::qinggan09) {
        return true;
    }

    if (!stable_owner.is_null()) {
        if (owner != stable_owner) {
            throw VoyemuError("QNX_PACKAGE_ACCEPTANCE",
                              "Screen producer changed during acceptance");
        }

        return true;
    }

    if (!qnx_composed_screen_owner(owner)) {
        return false;
    }

    stable_owner = owner;

    return true;
}

enum class QnxStartup {
    pending,
    cancelled,
    generation_changed,
    engine_exit,
    worker_exit,
    cont_rejected
};

// Session has already verified the QMP peer and drained the owned child's
// shutdown events. Silence, an unknown cont outcome and a reboot are not
// evidence that the guest failed.
inline QnxStartup qnx_startup_outcome(const Json &qnx, std::uint64_t generation, bool cancelled) {
    if (cancelled) {
        return QnxStartup::cancelled;
    }

    if (generation && qnx.at("generation") != generation) {
        return QnxStartup::generation_changed;
    }

    const auto &status = qnx.at("status");

    if (status == "exited") {
        return QnxStartup::engine_exit;
    }

    if (status == "graphics_worker_exited") {
        return QnxStartup::worker_exit;
    }

    if (status == "booting" && message_code(qnx.value("last_error", std::string{})) == "QMP_CONT") {
        return QnxStartup::cont_rejected;
    }

    return QnxStartup::pending;
}

// The MCU wire sequence is not the model revision. Reject a buffered pre-probe
// frame even without a typed projection, and never use an ACK from an earlier
// boot.
inline bool qnx_probe_frame(const Json &qnx, std::uint64_t revision, std::uint64_t timestamp) {
    const auto &presentation = qnx.at("presentation");
    const auto after = presentation.value("after_timestamp_ns", std::uint64_t{});

    return presentation.at("generation") == qnx.at("generation") && after && timestamp > after &&
           qnx.at("vehicle").value("source_sequence", std::uint64_t{}) >= revision;
}

// Free acceptance is typed ACK plus an owned native frame after that revision.
inline bool qnx_qinggan11_post_ack_frame(const Json &qnx, const Json &owner,
                                         const Json &stable_owner, std::uint64_t timestamp_ns,
                                         std::uint64_t minimum_source_revision,
                                         const Json &expected_projection) {
    if (!owner.is_object() || owner != stable_owner || !qnx_composed_screen_owner(owner) ||
        owner.value("source", std::string{}) != "original-OEM-Screen-BMP" ||
        !qnx.contains("vehicle") || !qnx.at("vehicle").is_object() ||
        !qnx.contains("presentation") || !qnx.at("presentation").is_object()) {
        return false;
    }

    const auto &vehicle = qnx.at("vehicle");
    const auto &presentation = qnx.at("presentation");

    if (vehicle.value("status", std::string{}) != "guest_acknowledged" ||
        !vehicle.contains("fields") || !vehicle.at("fields").is_number_integer() ||
        (!expected_projection.is_object() || !expected_projection.contains("projected_fields") ||
         vehicle.at("fields") != expected_projection.at("projected_fields")) ||
        !vehicle.contains("full_wire_verified") || vehicle.at("full_wire_verified") != false ||
        !qnx_mcu_delivery_scope(vehicle, expected_projection)) {
        return false;
    }

    if (!vehicle.contains("source_sequence") ||
        !vehicle.at("source_sequence").is_number_integer()) {
        return false;
    }

    const auto revision = vehicle.at("source_sequence").get<std::uint64_t>();

    if (!revision || revision > UINT32_MAX || revision < minimum_source_revision ||
        !presentation.contains("after_timestamp_ns") ||
        !presentation.at("after_timestamp_ns").is_number_integer()) {
        return false;
    }

    const auto after = presentation.at("after_timestamp_ns").get<std::uint64_t>();

    return after > 0 && timestamp_ns > after;
}

struct QnxAcceptanceProbe {
    std::uint64_t generation = 0, revision = 0;
    std::chrono::steady_clock::time_point sent{};

    void restart(const Json &qnx, Json &evidence) {
        evidence["restart"] = qnx.value("reboot", Json{{"from_generation", generation},
                                                       {"to_generation", qnx.at("generation")}});
        evidence.erase("input_probe");
        *this = {qnx.at("generation").get<std::uint64_t>()};
    }

    void begin(const std::filesystem::path &output, std::span<const std::uint8_t> png,
               Json &evidence) const {
        const auto initial = output / ("cluster-initial-" + std::to_string(generation) + ".png");
        output::write_artifact(initial, png);
        evidence["input_probe"] = {
                {"generation", generation},
                {"initial_frame", {{"file", initial.string()}, {"sha256", sha256_file(initial)}}}};
    }

    void patched(const Json &values, std::uint64_t source_revision, Json &evidence) {
        revision = source_revision;
        sent = std::chrono::steady_clock::now();
        evidence.at("input_probe").update({{"values", values}, {"revision", revision}});
    }

    bool ready(const Json &qnx, std::uint64_t timestamp) const {
        return revision && generation == qnx.at("generation") &&
               qnx_probe_frame(qnx, revision, timestamp) &&
               std::chrono::steady_clock::now() - sent >= std::chrono::seconds(5);
    }

    bool publish(const std::filesystem::path &output, std::span<const std::uint8_t> png,
                 Json &evidence, bool live, const Json &projection, std::uint64_t timestamp) const {
        if (!live) {
            return false;
        }

        const auto final = output / "cluster.png";
        output::write_artifact(final, png);
        auto &proof = evidence.at("input_probe");
        proof["guest_acknowledged"] = true;
        evidence["frame"] = {{"file", final.string()},
                             {"sha256", sha256_file(final)},
                             {"generation", generation}};

        if (!projection.is_null()) {
            const auto &initial = proof.at("initial_frame").at("sha256");
            proof.update({{"pixels_changed", evidence.at("frame").at("sha256") != initial},
                          {"visible_effect_verified", false},
                          {"scope", "typed" + projection.at("projected_fields").dump() +
                                            " ACK and owned OEM frame after ACK; visual values "
                                            "require inspection"},
                          {"frame_timestamp_ns", timestamp}});
        }

        return true;
    }
};

// Bounded cold acceptance: original OEM Screen frame, guest input ACK, shutdown.
// The request is generated from the current source build and local host bindings.
Json accept_qnx_images(const std::filesystem::path &root, const std::string &profile,
                       const std::filesystem::path &request,
                       const std::filesystem::path &fresh_output,
                       std::function<bool()> cancelled = {});
} // namespace voyemu

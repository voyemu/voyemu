#pragma once
#include "model.hpp"
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
namespace voyemu {
// Checks an ext4 image of the system partition against android.system_base of definition under
// the shared manifest meter and, when its content manifest matches the pin, moves the image into
// the fresh directory staged with manifest.tsv and receipt.json naming source. An empty
// image_sha256 takes the digest computed during the check. A differing manifest fails with
// SYSTEM_BASE and stages nothing.
void stage_system_base(const Json &definition, const std::string &profile_name,
                       const std::filesystem::path &image, const std::string &image_sha256,
                       std::string_view source, const std::filesystem::path &staged);
// Publishes staged as the system base of profile. A retained base moves to aside first and
// returns when staged cannot be published or does not resolve, so a failure keeps the old base.
void publish_system_base(const std::filesystem::path &root, std::string_view profile,
                         const Json &definition, const std::filesystem::path &staged,
                         const std::filesystem::path &aside);
// Whether a retained system base of profile matches its receipt, its image hashed in the meter of
// the retained originals; an invalid or differing base is fetched again.
bool retained_system_base(const std::filesystem::path &root, std::string_view profile,
                          const std::string &profile_name, const Json &definition);
// Reads the system partition of the vehicle serial over the adb executable into image, a fresh
// file in directory: the block device mounted as / (or /system), a dm device or a by-name system
// partition, streamed with dd under the byte meter. A vehicle without a root adbd switches to root
// for the read and back afterwards on every exit path; a failed switch back is reported with the
// error.
void read_vehicle_system_partition(const std::filesystem::path &adb, const std::string &serial,
                                   const std::filesystem::path &directory,
                                   const std::filesystem::path &image, std::uint64_t reserve);
// Fetches the system base of profile from the vehicle serial unless a retained base matches its
// receipt: reads the partition, checks its manifest against the profile pin and publishes it with
// a receipt of source vehicle. adb returns the pinned adb once the vehicle is needed.
void fetch_vehicle_system_base(const std::filesystem::path &root, std::string_view profile,
                               const std::string &profile_name, const Json &definition,
                               const std::function<std::filesystem::path()> &adb,
                               const std::string &serial, std::uint64_t reserve);
} // namespace voyemu

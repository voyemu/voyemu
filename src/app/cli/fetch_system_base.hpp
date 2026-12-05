#pragma once
#include "model.hpp"
#include <filesystem>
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
} // namespace voyemu

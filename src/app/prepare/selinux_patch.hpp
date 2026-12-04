#pragma once
#include "error.hpp"
#include "profile_identity.hpp"
#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
namespace voyemu {
// Pure pinned Android context transforms scoped by the platform and board of the profile. API30
// hash consumes patched CIL plus its mapping. Caller verifies whole-file input/output pins and
// dependency provenance.
std::string apply_can_early_policy_patch(ProfileScope scope, unsigned api, std::string_view input);
std::string apply_can_early_file_context_patch(ProfileScope scope, unsigned api,
                                               std::string_view input);
std::string apply_can_early_property_patch(ProfileScope scope, unsigned api,
                                           std::string_view input);
std::string apply_can_simulator_policy_patch(ProfileScope scope, unsigned api,
                                             std::string_view input);
std::string apply_can_simulator_context_patch(ProfileScope scope, unsigned api,
                                              std::string_view input);
std::string apply_selinux_context_patch(std::string_view id, unsigned api, std::string_view input);
struct Api30FileRecipe {
    std::string_view id, target, input_sha256, output_sha256;
};
inline constexpr std::array<Api30FileRecipe, 3> api30_file_recipes = {
        {{"selinux-services-api30", "/system/etc/selinux/plat_sepolicy.cil",
          "f6d5316e443b6830d5331e6586cc0fc1df2ea8a59853ae3b0870945990145a17",
          "ff445a22bb8718bed947ca97f05d091d0e62a87bb309165cc2c67945e7bd2d14"},
         {"selinux-service-contexts-api30", "/system/etc/selinux/plat_service_contexts",
          "e4a9f3406dc9c3ff5a03c4b478941e02bede17ee95798bdbce1a31cc33f40959",
          "ac366650a5d9e011d299845155d1319a1f35ec92e107cc1cded0973fa945f1b5"},
         {"selinux-hash-api30", "/system/etc/selinux/plat_sepolicy_and_mapping.sha256",
          "391829e0167f44415e54ba64692ad410b1398b16263869beb22e427130eae766",
          "99c1b908750a0a1320e160aa9b20dc0129c332e5667dbdb3c29f33982a55561a"}}};
// The qinggan11 graph keeps the car SELinux files and only exposes libqg_runtime.so to apps.
inline constexpr std::array<Api30FileRecipe, 1> qinggan11_api30_file_recipes = {
        {{"public-qg-runtime-api30", "/system/etc/public.libraries.txt",
          "34c43bf7099fc57daf2db5de07891eb20f76eafa6d9d8a4f4f01e0cefb48c070",
          "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763"}}};

inline std::span<const Api30FileRecipe> api30_file_recipes_for(std::string_view platform,
                                                               bool original_navi = false) {
    if (platform == "qinggan11") {
        return qinggan11_api30_file_recipes;
    }

    if (original_navi) {
        throw VoyemuError("QINGGAN11_ORIGINAL_NAVI",
                          "original Navi file recipes require the qinggan11 platform");
    }

    return api30_file_recipes;
}

inline std::span<const Api30FileRecipe> api30_file_recipes_for_profile(const Json &profile) {
    return api30_file_recipes_for(profile.value("platform", std::string{}),
                                  profile_feature(profile, "original_navi"));
}

struct BoundedCanbusPolicy {
    std::string cil;
    std::size_t applied, skipped;
};
// Bounds su by the OEM platform su rules (plat for API 28, system_ext for API 30) and the OEM
// vendor su_28_0 or su_30_0 rules whose target is self or a type the cil declares; API 28 also adds
// the A9 canbus services.
BoundedCanbusPolicy apply_bounded_canbus_policy(unsigned api, std::string_view cil,
                                                std::string_view oem_plat,
                                                std::string_view oem_vendor);
} // namespace voyemu

#pragma once
#include "error.hpp"
#include "model.hpp"
#include "profile_identity.hpp"
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace voyemu {
struct PinnedFilePatch {
    std::string id;
    unsigned api;
    std::filesystem::path input;
    std::string input_sha256, output_sha256;
    // The profile a scoped recipe records in its receipt, and the platform and board that admit it.
    std::string profile;
    std::optional<ProfileScope> scope;
};
struct Api30FileRecipe {
    std::string_view id, target, input_sha256, output_sha256;
};
// The qinggan11 graph keeps the car SELinux files and only exposes libqg_runtime.so to apps.
inline constexpr std::array<Api30FileRecipe, 1> qinggan11_api30_file_recipes = {
        {{"public-qg-runtime-api30", "/system/etc/public.libraries.txt",
          "34c43bf7099fc57daf2db5de07891eb20f76eafa6d9d8a4f4f01e0cefb48c070",
          "61307bd17de318871f19ed5effede9e65204d7c510e246d91155cc7162744763"}}};

// Other platforms install the car files unchanged and have no API30 file recipe.
inline std::span<const Api30FileRecipe> api30_file_recipes_for(std::string_view platform,
                                                               bool original_navi = false) {
    if (platform == "qinggan11") {
        return qinggan11_api30_file_recipes;
    }

    if (original_navi) {
        throw VoyemuError("QINGGAN11_ORIGINAL_NAVI",
                          "original Navi file recipes require the qinggan11 platform");
    }

    return {};
}

inline std::span<const Api30FileRecipe> api30_file_recipes_for_profile(const Json &profile) {
    return api30_file_recipes_for(profile.value("platform", std::string{}),
                                  profile_feature(profile, "original_navi"));
}

std::vector<std::string> native_file_patch_steps(std::string_view id);
// Entire graph is verified in memory; no partial batch is returned on failure.
std::vector<std::string> prepare_file_patches(std::span<const PinnedFilePatch> patches);
// The receipt entry that publish_file_patches writes for a patch and its output.
Json file_patch_receipt_entry(const PinnedFilePatch &patch);
// A new private draft and its provenance receipt become visible together.
void publish_file_patches(std::span<const PinnedFilePatch> patches,
                          const std::filesystem::path &destination);
} // namespace voyemu

#pragma once
#include "model.hpp"
#include "profile_identity.hpp"
#include <functional>
namespace voyemu {
// Exact profile bytes for preparation and publication. A selected build target resolves its
// pinned Android base, and named development kernels resolve by guest ABI, before any consumer
// computes the profile digest.
std::string authoring_profile_bytes(const std::filesystem::path &root, std::string_view profile,
                                    std::string_view target = {});
// Planners bind every physical input (recipe and SDK descriptor) to their existing guards.
std::string
authoring_profile_bytes(const std::filesystem::path &root, std::string_view profile,
                        const std::function<std::string(const std::filesystem::path &)> &read,
                        std::string_view target = {});
Json authoring_profile(const std::filesystem::path &root, std::string_view profile,
                       std::string_view target = {});
// The build target that deps and build prepare. name is empty for a profile without targets;
// translated tells a guest ABI that the host runs in software translation; preferred tells the
// only target whose guest ABI is the host ABI.
struct ProfileTargetSelection {
    std::string name;
    bool translated = false, preferred = false;
};
// Without a requested name, the only target whose guestAbi is host_abi; any declared target when
// requested. Neither, or several matching targets, stop with PROFILE_TARGET and the target list.
ProfileTargetSelection select_profile_target(const Json &definition, std::string_view requested,
                                             std::string_view host_abi);
// The default machine of a profile is machines/PROFILE, also for its preferred build target;
// another target names machines/PROFILE-TARGET. CLI and Voyemu API share this rule.
std::string profile_target_machine_name(std::string_view profile,
                                        const ProfileTargetSelection &selection);
Json profile_target_identity(const Json &definition);
// Only the resolved companion recipes and their output pins identify this cache.
std::string profile_companion_key(const Json &companion, const Json &originals);
// The authoring directory profiles/PROFILE of a valid profile id.
std::filesystem::path authoring_directory(const std::filesystem::path &root,
                                          std::string_view profile);
// The section of an authoring profile that a path of profile.json names: a file of files/, a recipe
// step of patches/ or a component directory.
enum class ProfileSection {
    files,
    patches,
    components
};
// Resolves a path of profile.json: relative to the section of the profile, or to the profile
// directory for a component, or an explicit shared resource voyemu/profiles/common*/SECTION/PATH
// of the section of its field. Traversal, a link from profiles/ onward, a linked or hard-linked
// file and a component tree with such an entry stop with PROFILE_PATH.
std::filesystem::path profile_path(const std::filesystem::path &root, std::string_view profile,
                                   ProfileSection section, const std::string &value);
// Every bundled definition declares a valid platform, board and title.
const Json &embedded_profile_catalog();
const Json &embedded_profile(std::string_view id);
Json dependency_profile(const std::filesystem::path &root, std::string_view id,
                        std::string_view target);
std::vector<std::string> embedded_profile_names();
// The bundled profiles that declare this platform and board, in catalog order.
std::vector<std::string> embedded_profile_names(ProfilePlatform platform, ProfileBoard board);
// Whether the bundled profile declares this platform and board; an id outside the catalog, such as
// a local copy, declares none.
bool embedded_profile_declares(std::string_view id, ProfilePlatform platform, ProfileBoard board);
// The Gauge observer that the profile-qnx.json of the bundled profile declares, such as "kanzi";
// empty when it declares none or the id is outside the catalog.
std::string embedded_profile_gauge_observer(std::string_view id);
// Whether a profile definition or a machine launch record declares this platform and board; a
// record without a platform declares none.
bool record_declares(const Json &record, ProfilePlatform platform, ProfileBoard board);
// Read-only patch declaration and dependency report for check. Build validates the recipe
// contents and input bytes.
Json declared_patch_plan(const Json &definition);
} // namespace voyemu

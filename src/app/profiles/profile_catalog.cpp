#include "profile_catalog.hpp"
#include "android_engine.hpp"
#include "base_image.hpp"
#include "check.hpp"
#include "cli_messages.hpp"
#include "embedded_data.hpp"
#include "error.hpp"
#include "file_patch.hpp"
#include "os/fs.hpp"
#include "process.hpp"
#include "qinggan11_startup.hpp"
#include "quickboot.hpp"
#include "toolchain_manifest.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <regex>
#include <stdexcept>
namespace voyemu {
#include "profile_catalog.inc"

namespace {
constexpr std::size_t max_profile_bytes = 1 << 20;

std::string profile_bytes(const std::filesystem::path &file) {
    const auto epoch = cache_file_identity(file);
    const auto bytes = read_private_json_bytes(file, max_profile_bytes);

    if (cache_file_identity(file) != epoch) {
        throw VoyemuError("PROFILE_CHANGED", "profile input changed while reading");
    }

    return bytes;
}

bool only_fields(const Json &object, std::initializer_list<std::string_view> fields) {
    if (!object.is_object()) {
        return false;
    }

    for (auto it = object.begin(); it != object.end(); ++it) {
        if (std::find(fields.begin(), fields.end(), it.key()) == fields.end()) {
            return false;
        }
    }

    return true;
}

// Resolve only authoring references, not inline pins or prepared machine snapshots.
void resolve_named_kernel(Json &kernel, std::string_view abi) {
    const auto name = kernel.get<std::string>();
    const auto &manifest = embedded_toolchain_manifest();
    const auto kernels = manifest.find("developmentKernels");
    const Check need{"PROFILE_INVALID"};

    need(kernels != manifest.end() && kernels->contains(name),
         "unknown development kernel " + name);
    const auto &recipe = kernels->at(name);
    const auto pin = recipe.find(abi);
    need(!abi.empty() && pin != recipe.end() && pin->is_object() && pin->contains("abi") &&
                 pin->at("abi") == abi,
         "development kernel " + name + " has no pin for ABI " + std::string(abi));
    kernel = *pin;
}

bool resolve_development_kernels(Json &definition) {
    bool resolved = false;
    const auto android = definition.find("android");

    if (android != definition.end() && android->contains("development_kernel") &&
        android->at("development_kernel").is_string()) {
        const auto package = android->value("package", std::string{});
        resolve_named_kernel(android->at("development_kernel"),
                             android_package_identity(package).abi);
        resolved = true;
    }

    const auto targets = definition.find("targets");

    if (targets != definition.end() && targets->is_object()) {
        for (auto &entry : *targets) {
            if (entry.contains("developmentKernel") && entry.at("developmentKernel").is_string()) {
                const auto abi = entry.find("guestAbi");
                const auto target_abi = abi != entry.end() && abi->is_string()
                                                ? abi->get<std::string>()
                                                : std::string{};
                resolve_named_kernel(entry.at("developmentKernel"), target_abi);
                resolved = true;
            }
        }
    }

    return resolved;
}

// A target contributes ABI-specific inputs and destinations to the shared firmware recipe.
Json merge_target_recipe(Json recipe, const Json &variant) {
    const Check need{"PROFILE_TARGET"};

    need(only_fields(variant, {"original", "components", "install", "removeInstall",
                               "companionFiles", "companionImages"}),
         "invalid target recipe overrides");
    need(recipe.is_object(), "shared profile recipe must be an object");

    // A target may extend a section that the shared recipe leaves empty.
    for (const auto *section : {"original", "components"}) {
        if (variant.contains(section)) {
            const auto &entries = variant.at(section);
            auto &shared = recipe[section];

            if (shared.is_null()) {
                shared = Json::object();
            }

            need(entries.is_object() && shared.is_object(),
                 "target artifact declarations must be objects");
            shared.update(entries);
        }
    }

    for (const auto *section : {"install", "removeInstall"}) {
        if (variant.contains(section)) {
            const auto &entries = variant.at(section);
            auto &install = recipe[section];

            if (install.is_null()) {
                install = Json::array();
            }

            need(entries.is_array() && install.is_array(), "target installations must be arrays");

            for (const auto &entry : entries) {
                install.push_back(entry);
            }
        }
    }

    for (const auto &[field, section] :
         {std::pair{"companionFiles", "files"}, std::pair{"companionImages", "images"}}) {
        if (variant.contains(field)) {
            const auto &entries = variant.at(field);
            const auto companion = recipe.find("companion");
            need(entries.is_object() && companion != recipe.end() && companion->is_object() &&
                         companion->value(section, Json{}).is_object(),
                 "target companion declarations require a shared companion");
            (*companion)[section].update(entries);
        }
    }

    return recipe;
}

void apply_target_recipe(Json &definition, Json &target, const Json &recipe) {
    const Check need{"PROFILE_TARGET"};

    need(only_fields(recipe, {"original", "components", "patches", "files", "removeInstall",
                              "install", "companion", "carAudio"}),
         "invalid shared target recipe");
    // Fetch imports the owner inputs of the profile for every target, so a target adds only the
    // companion outputs that build derives.
    const auto declared_companion = recipe.value("companion", Json::object());
    const auto companion_files = declared_companion.is_object()
                                         ? declared_companion.value("files", Json::object())
                                         : Json{};
    const auto shared_originals = definition.value("original", Json::object());
    const auto target_originals = recipe.value("original", Json::object());

    for (const auto &[id, entry] : target_originals.items()) {
        (void)entry;
        need(companion_files.is_object() && companion_files.contains(id) &&
                     !shared_originals.contains(id),
             "a target original must be a new companion output: " + id);
    }

    for (const auto *section : {"original", "components", "patches", "files"}) {
        if (!recipe.contains(section)) {
            continue;
        }

        const auto &entries = recipe.at(section);
        need(entries.is_object(), "target artifact declarations must be objects");
        auto &shared = definition[section];

        if (shared.is_null()) {
            shared = Json::object();
        }

        need(shared.is_object(), "shared artifact declarations must be objects");

        for (const auto &[id, entry] : entries.items()) {
            if (std::string_view(section) == "components" && entry.is_null()) {
                need(shared.erase(id) == 1, "target removes an unknown shared component");
            } else {
                shared[id] = entry;
            }
        }
    }

    need(definition.contains("install"), "shared installation list required");
    auto &install = definition.at("install");
    const auto removed = recipe.value("removeInstall", Json::array());
    const auto added = recipe.value("install", Json::array());
    need(install.is_array() && removed.is_array() && added.is_array(),
         "target installation changes must be arrays");

    for (const auto &artifact : removed) {
        const auto matches = [&](const Json &entry) {
            return entry.is_object() && entry.value("artifact", Json{}) == artifact;
        };
        need(artifact.is_string() && std::ranges::count_if(install, matches) == 1,
             "target must remove exactly one shared installation");
        install.erase(std::ranges::find_if(install, matches));
    }

    for (const auto &entry : added) {
        install.push_back(entry);
    }

    if (recipe.contains("companion")) {
        const auto &companion = recipe.at("companion");
        need(companion.is_object() && companion.value("files", Json{}).is_object(),
             "target companion must declare its files");
        target["companion"] = companion;
        target["companionKey"] = profile_companion_key(companion,
                                                       recipe.value("original", Json::object()));
    }

    if (recipe.contains("carAudio")) {
        const auto &audio = recipe.at("carAudio");
        need(only_fields(audio, {"sdkHookDexSha256"}) && audio.size() == 1 &&
                     audio.at("sdkHookDexSha256").is_string() &&
                     sha256_text(audio.at("sdkHookDexSha256").get<std::string>()),
             "target car audio must pin the SDK hook digest");
        target["carAudio"] = audio;
    }
}

// Resolve the selected SDK base, kernel and recipe before embedding the portable profile.
Json resolve_target(Json definition, std::string_view name,
                    const std::function<Json(const std::string &)> &read_base) {
    const Check need{"PROFILE_TARGET"};
    const auto &targets = definition.at("targets");

    need(targets.is_object() && targets.contains(name) && !definition.contains("target"),
         "invalid build target catalogue");
    const auto entry = targets.at(std::string(name));
    need(only_fields(entry, {"guestAbi", "preparation", "androidBase", "developmentKernel",
                             "emulator", "sdkElfPatch", "recipe"}),
         "unknown build target field");
    const auto abi = entry.value("guestAbi", std::string{}),
               preparation = entry.value("preparation", std::string{});
    need((abi == "arm64-v8a" || abi == "x86_64") && preparation == "sdk",
         "build target requires a supported guest ABI and preparation");
    Json target = {{"name", name}, {"guestAbi", abi}, {"preparation", preparation}};
    // A development kernel boots one ABI; a target of another ABI never falls back to the stock
    // kernel of its base silently.
    auto kernel = entry.value("developmentKernel",
                              definition.at("android").value("development_kernel", Json{}));
    need(kernel.is_null() || (kernel.is_object() && kernel.value("abi", std::string{}) == abi),
         "build target " + std::string(name) + " runs an " + abi +
                 " guest and requires developmentKernel of that ABI");

    if (entry.contains("androidBase")) {
        const auto base_name = entry.value("androidBase", std::string{});
        need(valid_profile_name(base_name), "build target requires a valid Android base name");
        auto base = read_base(base_name);
        need(base.is_object() && base.contains("clean_base") &&
                     !base.contains("development_kernel"),
             "build target requires a pinned stock Android base");
        const auto &android = definition.at("android");
        const auto features = android.value("features", Json::object());

        if (!features.empty()) {
            base["features"].update(features);
        }

        // The car SELinux files come from the profile, so their ODM layer follows them onto any
        // Android base.
        if (android.contains("selinux_layer")) {
            base["selinux_layer"] = android.at("selinux_layer");
        }

        const auto original = android_package_identity(android.value("package", std::string{}));
        const auto sdk = android_package_identity(base.value("package", std::string{}));

        if (sdk.api == 30 && sdk.abi == "x86_64" && original.api == sdk.api &&
            original.abi == "arm64-v8a" && base.contains("native_bridge")) {
            target["oemRecipeAbi"] = original.abi;
        }

        definition["android"] = std::move(base);
        target["androidBase"] = base_name;
    }

    need(android_package_identity(definition.at("android").value("package", std::string{})).abi ==
                 abi,
         "build target ABI differs from its Android base");

    if (kernel.is_null()) {
        definition["android"].erase("development_kernel");
    } else {
        definition["android"]["development_kernel"] = std::move(kernel);
    }

    if (entry.contains("emulator")) {
        const auto &emulator = entry.at("emulator");
        const auto memory = emulator.is_object() ? emulator.value("memory", Json(4096)) : Json{};
        need(only_fields(emulator, {"acceleration", "gpuMode", "memory", "audioOutput"}) &&
                     emulator.value("acceleration", Json("required")) == "required" &&
                     emulator.value("audioOutput", Json(false)).is_boolean() &&
                     emulator.value("gpuMode", Json("host")).is_string() &&
                     android_renderer_supported(
                             emulator.value("gpuMode", Json("host")).get<std::string>()) &&
                     memory.is_number_integer() && memory >= 512 && memory <= 16384,
             "invalid build target emulator settings");
        definition["emulator"].update(emulator);
    }

    if (entry.contains("sdkElfPatch")) {
        const auto &patch = entry.at("sdkElfPatch");
        need(abi == "x86_64" &&
                     only_fields(patch,
                                 {"target", "bytes", "inputSha256", "outputSha256", "edits"}) &&
                     patch.size() == 5 && patch.at("target").is_string() &&
                     patch.at("bytes").is_number_integer() && patch.at("inputSha256").is_string() &&
                     patch.at("outputSha256").is_string() && patch.at("edits").is_array(),
             "invalid x86 SDK ELF patch");
        target["sdkElfPatch"] = patch;
    }

    if (definition.contains("recipe") || entry.contains("recipe")) {
        need(definition.contains("recipe"), "shared profile recipe required");
        const auto recipe = merge_target_recipe(definition.at("recipe"),
                                                entry.value("recipe", Json::object()));
        apply_target_recipe(definition, target, recipe);
        definition.erase("recipe");
    }

    definition.erase("targets");
    definition["target"] = std::move(target);

    return definition;
}
} // namespace

std::string profile_companion_key(const Json &companion, const Json &originals) {
    const Check need{"PROFILE_TARGET"};
    Json pins = Json::object();

    for (const auto &[id, file] : companion.at("files").items()) {
        (void)file;
        need(originals.contains(id), "target companion output must be pinned: " + id);
        pins[id] = originals.at(id);
    }

    return sha256_bytes(Json{{"companion", companion}, {"original", pins}}.dump());
}

std::filesystem::path authoring_directory(const std::filesystem::path &root,
                                          std::string_view name) {
    if (!valid_profile_name(name)) {
        throw VoyemuError("PROFILE_INVALID", "valid profile id required");
    }

    return root / "profiles" / std::string(name);
}

std::filesystem::path profile_path(const std::filesystem::path &root, std::string_view profile,
                                   ProfileSection section, const std::string &value) {
    const std::string kind = section == ProfileSection::files     ? "files"
                             : section == ProfileSection::patches ? "patches"
                                                                  : "components";
    const auto fail = [](const char *message) {
        throw VoyemuError("PROFILE_PATH", message);
    };
    const auto profiles = root / "profiles";
    std::filesystem::path path;

    if (value.starts_with("voyemu/")) {
        static const std::regex shared(
                R"(voyemu/profiles/(common(?:-[a-z0-9]+)*)/(files|patches|components)/)"
                R"(([a-z0-9][a-z0-9._-]{0,127}(?:/[a-z0-9][a-z0-9._-]{0,127})*))");
        std::smatch match;

        if (!std::regex_match(value, match, shared) || match[2].str() != kind) {
            fail("shared resource of profiles/common* in the section of its field required");
        }

        path = profiles / match[1].str() / kind / match[3].str();
    } else {
        const std::filesystem::path relative(value);
        bool safe = !value.empty() && value.size() <= 1024 && !relative.has_root_path() &&
                    relative.lexically_normal() == relative &&
                    value.find_first_of("\\:\r\n") == std::string::npos;

        for (const auto &part : relative) {
            safe = safe && part != "." && part != "..";
        }

        if (!safe) {
            fail("safe profile-relative path required");
        }

        path = section == ProfileSection::components
                       ? authoring_directory(root, profile) / relative
                       : authoring_directory(root, profile) / kind / relative;
    }

    auto probe = profiles;

    for (const auto &part : path.lexically_relative(profiles)) {
        probe /= part;

        if (std::filesystem::is_symlink(std::filesystem::symlink_status(probe)) ||
            os::reparse_point(probe)) {
            fail("linked profile path rejected");
        }
    }

    const auto status = std::filesystem::symlink_status(path);

    if (!std::filesystem::exists(status)) {
        return path;
    }

    if (section != ProfileSection::components) {
        if (!std::filesystem::is_regular_file(status) ||
            std::filesystem::hard_link_count(path) != 1) {
            fail("ordinary profile file required");
        }

        return path;
    }

    if (!std::filesystem::is_directory(status)) {
        fail("component directory required");
    }

    for (const auto &entry : std::filesystem::recursive_directory_iterator(path)) {
        const auto type = entry.symlink_status();

        if (std::filesystem::is_symlink(type) || os::reparse_point(entry.path()) ||
            (!std::filesystem::is_directory(type) &&
             !(std::filesystem::is_regular_file(type) &&
               std::filesystem::hard_link_count(entry.path()) == 1))) {
            fail("ordinary component tree required");
        }
    }

    return path;
}

std::string authoring_profile_bytes(const std::filesystem::path &root, std::string_view name,
                                    std::string_view target) {
    return authoring_profile_bytes(root, name, profile_bytes, target);
}

std::string
authoring_profile_bytes(const std::filesystem::path &root, std::string_view name,
                        const std::function<std::string(const std::filesystem::path &)> &read,
                        std::string_view target) {
    const auto bytes = read(authoring_directory(root, name) / "profile.json");
    auto source = Json::parse(bytes);
    const bool resolved_kernels = resolve_development_kernels(source);

    if (!target.empty()) {
        if (!source.contains("targets") || source.value("id", std::string{}) != name) {
            throw VoyemuError("PROFILE_TARGET",
                              "profile does not declare the selected build target");
        }

        return resolve_target(source, target,
                              [&](const std::string &base) {
                                  return Json::parse(read(root / "profiles/common/android-bases" /
                                                          (base + ".json")));
                              })
                       .dump(2) +
               "\n";
    }

    return resolved_kernels ? source.dump(2) + "\n" : bytes;
}

Json authoring_profile(const std::filesystem::path &root, std::string_view name,
                       std::string_view target) {
    return Json::parse(authoring_profile_bytes(root, name, target));
}

namespace {
// The build targets of a profile for messages, in catalog order.
std::string profile_target_list(const Json &targets) {
    std::string result;

    for (const auto &[name, entry] : targets.items()) {
        result += (result.empty() ? "" : ", ") + name + " (" +
                  entry.value("guestAbi", std::string{}) + ")";
    }

    return result;
}
} // namespace

ProfileTargetSelection select_profile_target(const Json &definition, std::string_view requested,
                                             std::string_view host_abi) {
    if (!definition.contains("targets")) {
        if (!requested.empty()) {
            throw cli::LocalizedError("PROFILE_TARGET", "error.profile_target_single");
        }

        return {};
    }

    const auto &targets = definition.at("targets");

    if (!targets.is_object() || targets.empty()) {
        throw VoyemuError("PROFILE_TARGET", "invalid build target catalogue");
    }

    std::string preferred;
    unsigned matching = 0;

    for (const auto &[name, entry] : targets.items()) {
        if (entry.is_object() && entry.value("guestAbi", std::string{}) == host_abi) {
            preferred = name;
            ++matching;
        }
    }

    if (matching != 1) {
        preferred.clear();
    }

    const std::string selected = requested.empty() ? preferred : std::string(requested);

    if (selected.empty()) {
        throw cli::LocalizedError(
                "PROFILE_TARGET", "error.profile_target_default",
                {{"abi", std::string(host_abi)}, {"targets", profile_target_list(targets)}});
    }

    if (!targets.contains(selected)) {
        throw cli::LocalizedError(
                "PROFILE_TARGET", "error.profile_target_missing",
                {{"target", selected}, {"targets", profile_target_list(targets)}});
    }

    return {selected, targets.at(selected).value("guestAbi", std::string{}) != host_abi,
            selected == preferred};
}

std::string profile_target_machine_name(std::string_view profile,
                                        const ProfileTargetSelection &selection) {
    if (selection.name.empty() || selection.preferred) {
        return std::string(profile);
    }

    return std::string(profile) + "-" + selection.name;
}

Json profile_target_identity(const Json &definition) {
    if (!definition.contains("target")) {
        return nullptr;
    }

    const auto &target = definition.at("target");

    return {{"name", target.at("name")},
            {"abi", target.at("guestAbi")},
            {"base_sha256", definition.at("android").at("sha256")}};
}

const Json &embedded_profile_catalog() {
    static const Json catalog = [] {
        auto parsed =
                Json::parse(inflate_embedded(embedded_catalog_json, embedded_catalog_json_size));

        for (auto &record : parsed) {
            auto &definition = record.at("definition");

            if (resolve_development_kernels(definition)) {
                record["sha256"] = sha256_bytes(definition.dump(2) + "\n");
            }

            (void)profile_platform(definition);
            (void)profile_board(definition);
            (void)profile_title(definition);
        }

        return parsed;
    }();

    return catalog;
}

const Json &embedded_profile(std::string_view id) {
    for (const auto &record : embedded_profile_catalog()) {
        if (record.at("id") == id) {
            return record;
        }
    }

    throw VoyemuError("PROFILE_NOT_FOUND", "profile is not bundled");
}

Json dependency_profile(const std::filesystem::path &root, std::string_view id,
                        std::string_view target) {
    const auto file = authoring_directory(root, id) / "profile.json";

    if (std::filesystem::exists(std::filesystem::symlink_status(file))) {
        return authoring_profile(root, id, target);
    }

    const auto &record = embedded_profile(id);
    const auto &definition = record.at("definition");

    if (target.empty()) {
        return definition;
    }

    return resolve_target(definition, target, [&](const std::string &base) {
        return record.at("bases").at(base);
    });
}

std::vector<std::string> embedded_profile_names() {
    std::vector<std::string> result;

    for (const auto &record : embedded_profile_catalog()) {
        result.push_back(record.at("id").get<std::string>());
    }

    return result;
}

std::vector<std::string> embedded_profile_names(ProfilePlatform platform, ProfileBoard board) {
    std::vector<std::string> result;

    for (const auto &record : embedded_profile_catalog()) {
        const auto &definition = record.at("definition");

        if (profile_platform(definition) == platform && profile_board(definition) == board) {
            result.push_back(record.at("id").get<std::string>());
        }
    }

    return result;
}

bool embedded_profile_declares(std::string_view id, ProfilePlatform platform, ProfileBoard board) {
    for (const auto &record : embedded_profile_catalog()) {
        if (record.at("id") == id) {
            const auto &definition = record.at("definition");

            return profile_platform(definition) == platform && profile_board(definition) == board;
        }
    }

    return false;
}

std::string embedded_profile_gauge_observer(std::string_view id) {
    for (const auto &record : embedded_profile_catalog()) {
        if (record.at("id") == id) {
            return record.value("gauge_observer", std::string{});
        }
    }

    return {};
}

bool record_declares(const Json &record, ProfilePlatform platform, ProfileBoard board) {
    return record.is_object() && record.contains("platform") &&
           profile_platform(record) == platform && profile_board(record) == board;
}

Json declared_patch_plan(const Json &definition) {
    const auto patches = definition.value("patches", Json::object());

    if (!patches.is_object()) {
        throw VoyemuError("PREPARATION_SCHEMA", "patches must be an object");
    }

    const auto android = definition.value("android", Json::object());
    const auto base_api =
            android.is_object()
                    ? android_package_identity(android.value("package", std::string{})).api
                    : 0U;
    const bool native_api28 = base_api == 28, api30 = base_api == 30;
    const bool original_navi = original_navi_requested(definition);

    if (original_navi || free731_usb_test_volume_visibility(definition)) {
        original_navi_preflight(definition, 30);
    }

    Json ordered = Json::array();
    std::map<std::string, unsigned> state;
    std::function<void(const std::string &)> visit;
    visit = [&](const std::string &id) {
        if (!patches.contains(id)) {
            throw VoyemuError("PREPARATION_REFERENCE", "unknown patch " + id);
        }

        if (state[id] == 2) {
            return;
        }

        if (state[id] == 1) {
            throw VoyemuError("PREPARATION_CYCLE", "patch dependency cycle at " + id);
        }

        state[id] = 1;
        const auto &patch = patches.at(id);
        const auto type = patch.at("type").get<std::string>();
        const bool qinggan11 = record_declares(definition, ProfilePlatform::qinggan11,
                                               ProfileBoard::sa8155),
                   passion = record_declares(definition, ProfilePlatform::passion,
                                             ProfileBoard::sa8155);
        const bool secondary_binding = (qinggan11 && id == "api30-secondary-navigation") ||
                                       (passion && id == "passion-api30-secondary-navigation");
        // Every Passion target composes one SDK services graph and pins its result through the
        // automotive audio declaration; the profile without a target shows the same graph.
        const bool secondary_jar =
                secondary_binding && api30 &&
                ((qinggan11 && patch == Json{{"type", "jar"},
                                             {"input", "android:/system/framework/services.jar"},
                                             {"steps", Json::array({id + ".json"})}}) ||
                 (passion &&
                  (!definition.contains("target") || passion_car_audio_requested(definition)) &&
                  patch == Json{{"type", "jar"},
                                {"input", "android:/system/framework/services.jar"},
                                {"steps", Json::array({"passion-api30-secondary-navigation.json",
                                                       "passion-api30-display-power.json",
                                                       "passion-api30-input-manager.json",
                                                       "passion-api30-audio-render-mix.json"})}}));
        const bool audio_consumer_jar =
                qinggan11 && id == "QGAPI" && api30 &&
                qinggan11_pinned_original(definition.value("original", Json::object())
                                                  .value("QGAPI", Json::object())) &&
                patch == Json{{"type", "jar"},
                              {"input", "original:QGAPI"},
                              {"steps", Json::array({"api30-audio-consumer.json"})}};
        const bool original_jar =
                original_navi && api30 &&
                (patch == Json{{"type", "jar"},
                               {"input", "component:view-observation"},
                               {"steps", Json::array({original_navi_egl})}} ||
                 patch == Json{{"type", "jar"},
                               {"input", original_navi_services_input(definition)},
                               {"steps", original_navi_services_steps(definition)}} ||
                 (qinggan11_pinned_original(definition.value("original", Json::object())
                                                    .value("QGAPI", Json::object())) &&
                  patch == Json{{"type", "jar"},
                                {"input", "original:QGAPI"},
                                {"steps", original_navi_qgapi_steps(definition)}}) ||
                 patch == Json{{"type", "jar"},
                               {"input", "original:QGVehicle"},
                               {"steps", Json::array({"original-navi-vehicle.json"})}});

        if (type != "apk" && type != "dex" && type != "file" && !secondary_jar &&
            !audio_consumer_jar && !original_jar) {
            throw VoyemuError("PREPARATION_SCHEMA", "unsupported patch type");
        }

        Json dependencies = Json::array({patch.at("input")});

        if (patch.contains("uses")) {
            if (!patch.at("uses").is_array()) {
                throw VoyemuError("PREPARATION_SCHEMA", "uses must be an array");
            }

            for (const auto &reference : patch.at("uses")) {
                dependencies.push_back(reference);
            }
        }

        for (const auto &reference : dependencies) {
            const auto ref = reference.get<std::string>();
            const auto separator = ref.find(':');

            if (separator == std::string::npos || separator + 1 == ref.size()) {
                throw VoyemuError("PREPARATION_REFERENCE", "malformed reference");
            }

            const auto kind = ref.substr(0, separator), name = ref.substr(separator + 1);

            if (kind == "patched") {
                visit(name);
            } else if (kind == "original" || kind == "component") {
                const auto group = kind == "original" ? "original" : "components";

                if (!definition.contains(group) || !definition.at(group).contains(name)) {
                    throw VoyemuError("PREPARATION_REFERENCE", "unknown " + ref);
                }
            } else if (kind != "android") {
                throw VoyemuError("PREPARATION_REFERENCE", "unsupported " + kind);
            }
        }

        state[id] = 2;
        Json node = {{"id", id}, {"type", type}, {"dependencies", dependencies}};
        const auto native_steps = native_file_patch_steps(id);

        if (type == "file" && !native_steps.empty() && patch.contains("steps") &&
            patch.at("steps") == Json(native_steps)) {
            if (native_api28) {
                node["native_recipe"] = {
                        {"id", id}, {"api", 28}, {"scope", "pinned-file-draft-handler"}};
            } else {
                node["native_recipe_unavailable"] = "android_api_not_supported";
            }
        }

        ordered.push_back(std::move(node));
    };

    for (auto it = patches.begin(); it != patches.end(); ++it) {
        visit(it.key());
    }

    return {{"schema", 1},
            {"scope", "declared-patch-dependencies"},
            {"executable", false},
            {"patches", ordered}};
}
} // namespace voyemu

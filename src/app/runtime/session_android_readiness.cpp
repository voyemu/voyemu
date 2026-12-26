#include "android_multidisplay.hpp"
#include "error.hpp"
#include "session_internal.hpp"
#include <charconv>

namespace voyemu {
using namespace session_detail;

std::array<std::int64_t, 2> AndroidMultimediaScreens::extent() const {
    // Match the zero defaults passed to add_avd_screens by runtime_avd_config.
    const std::int64_t x = secondary.x_offset.value_or(0), y = secondary.y_offset.value_or(0);

    return {std::max<std::int64_t>(primary.width, x + secondary.width) -
                    std::min<std::int64_t>(0, x),
            std::max<std::int64_t>(primary.height, y + secondary.height) -
                    std::min<std::int64_t>(0, y)};
}

AndroidMultimediaScreens android_multimedia_screens(const Json &displays) {
    auto screens = android_screens(displays);

    if (screens.size() < 2 || screens.at(1).role != "secondary") {
        throw VoyemuError("PROFILE_SCREENS",
                          "multimedia readiness requires a secondary Android screen");
    }

    return {std::move(screens[0]), std::move(screens[1])};
}

// DMS reports the same provider in base and override. Never assemble an identity from
// separate records: a stale override can describe a different logical display.
std::optional<AndroidDisplayRoles> android_display_roles(const Screen &secondary,
                                                         const std::optional<Screen> &rear,
                                                         const std::string &displays) {
    if (displays.size() > 128 * 1024) {
        return std::nullopt;
    }

    constexpr std::string_view
            second_id = "uniqueId \"virtual:com.android.emulator.multidisplay:1234562\"",
            rear_id = "uniqueId \"virtual:com.android.emulator.multidisplay:1234563\"";
    AndroidDisplayRoles roles{};
    std::set<int> ids;
    int id = -1;
    std::map<std::string, std::string> fields;
    auto finish = [&]() {
        if (id < 0) {
            return true;
        }

        const auto &name = fields["mPrimaryDisplayDevice"];
        const auto &base = fields["mBaseDisplayInfo"];
        const bool back = base.find(rear_id) != std::string::npos;

        if (!back && name != "Emulator2D" && name != "Emulator 2D Display") {
            return base.find(second_id) == std::string::npos;
        }

        const auto number = std::to_string(id);

        if (!id || fields["mDisplayId"] != number ||
            (back ? roles.rear.has_value() : roles.secondary != 0)) {
            return false;
        }

        const Screen *screen = back ? (rear ? &*rear : nullptr) : &secondary;
        const auto valid = [&](const std::string &info) {
            if (!info.starts_with("DisplayInfo{\"" + name + "\", ") || !info.ends_with('}')) {
                return false;
            }

            std::string_view rest(info);
            rest.remove_suffix(1);
            unsigned identity = 0, logical = 0, geometry = 0, power = 0;

            while (!rest.empty()) {
                const auto end = rest.find(", ");
                auto field = rest.substr(0, end);
                rest = end == rest.npos ? std::string_view{} : rest.substr(end + 2);

                if (field.starts_with("uniqueId ")) {
                    if (++identity != 1 || field != (back ? rear_id : second_id)) {
                        return false;
                    }
                } else if (field.starts_with("displayId ")) {
                    if (++logical != 1 || field != "displayId " + number) {
                        return false;
                    }
                } else if (field.starts_with("real ")) {
                    if (++geometry != 1 ||
                        (screen && field != "real " + std::to_string(screen->width) + " x " +
                                                    std::to_string(screen->height))) {
                        return false;
                    }
                } else if (field.starts_with("state ")) {
                    if (++power != 1 || (screen && field != "state ON")) {
                        return false;
                    }
                }
            }

            return identity && logical && geometry && power;
        };
        const auto &override_info = fields["mOverrideDisplayInfo"];

        if (!valid(base) ||
            (!override_info.empty() && override_info != "null" && !valid(override_info))) {
            return false;
        }

        if (back) {
            roles.rear = id;
        } else {
            roles.secondary = id;
        }

        return true;
    };
    std::istringstream input(displays);
    std::string line;
    const bool section = displays.find("Logical Displays:") != std::string::npos;
    bool reading = !section;

    while (std::getline(input, line)) {
        const auto indent = line.find_first_not_of(" \t\r");

        if (section && !reading) {
            reading = indent != line.npos && line.find("Logical Displays:") == indent;
            continue;
        }

        if (section && indent == 0 && !line.starts_with("Display ")) {
            break;
        }

        line.erase(0, indent);

        if (line.ends_with('\r')) {
            line.pop_back();
        }

        if (line.starts_with("Display ") && line.ends_with(':') && line.size() > 9 &&
            std::isdigit(static_cast<unsigned char>(line[8]))) {
            if (!finish()) {
                return std::nullopt;
            }

            fields.clear();
            const auto end = line.data() + line.size() - 1;
            const auto parsed = std::from_chars(line.data() + 8, end, id);

            if (parsed.ec != std::errc{} || parsed.ptr != end || !ids.insert(id).second) {
                return std::nullopt;
            }
        } else if (id >= 0) {
            const auto equal = line.find('=');
            const auto key = line.substr(0, equal);

            if ((key == "mDisplayId" || key == "mPrimaryDisplayDevice" ||
                 key == "mBaseDisplayInfo" || key == "mOverrideDisplayInfo") &&
                (equal == line.npos || !fields.emplace(key, line.substr(equal + 1)).second)) {
                return std::nullopt;
            }
        }
    }

    if (!finish() || !roles.secondary || (rear && !roles.rear)) {
        return std::nullopt;
    }

    return roles;
}

static std::optional<unsigned>
secondary_display_for(const Screen &expected, const std::string &displays,
                      const std::string &windows, std::string_view component,
                      bool provider_only = false, std::string_view state = "ON",
                      bool canonical = false) {
    if (displays.size() > 128 * 1024 || windows.size() > 128 * 1024) {
        return std::nullopt;
    }

    static const std::regex display_header(R"((?:^|\n)\s*Display (\d+):)"),
            geometry(R"(\breal (\d+) x (\d+)([, \t\r\n]|$))");
    const auto width = std::to_string(expected.width), height = std::to_string(expected.height);
    std::vector<std::pair<std::size_t, unsigned>> ids;

    for (auto it = std::sregex_iterator(displays.begin(), displays.end(), display_header);
         it != std::sregex_iterator(); ++it) {
        ids.emplace_back(static_cast<std::size_t>(it->position()),
                         static_cast<unsigned>(std::stoul((*it)[1])));
    }

    std::optional<unsigned> secondary;

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto end = i + 1 < ids.size() ? ids[i + 1].first : displays.size();
        const auto block = displays.substr(ids[i].first, end - ids[i].first);

        if (ids[i].second == 0 ||
            !std::regex_search(
                    block,
                    std::regex(
                            R"((?:^|\n)\s*mPrimaryDisplayDevice=(?:Emulator2D|Emulator 2D Display)\r?(?:\n|$))"))) {
            continue;
        }

        bool sized = false;

        for (auto it = std::sregex_iterator(block.begin(), block.end(), geometry);
             it != std::sregex_iterator(); ++it) {
            if (canonical && (*it)[3] != ",") {
                continue;
            }

            const bool matches = (*it)[1] == width && (*it)[2] == height;

            if (canonical && !matches) {
                return std::nullopt;
            }

            sized = sized || matches;
        }

        if (canonical) {
            if (ids[i].second != 1 || !sized) {
                return std::nullopt;
            }

            static const std::regex unique(R"id(uniqueId "([^"]+)")id");
            bool found = false;

            for (auto it = std::sregex_iterator(block.begin(), block.end(), unique);
                 it != std::sregex_iterator(); ++it) {
                found = true;

                if ((*it)[1] != "virtual:com.android.emulator.multidisplay:1234562") {
                    return std::nullopt;
                }
            }

            if (!found) {
                return std::nullopt;
            }

            static const std::regex power(R"(state ([A-Z_]+),)");
            bool powered = false;

            if (!state.empty()) {
                for (auto it = std::sregex_iterator(block.begin(), block.end(), power);
                     it != std::sregex_iterator(); ++it) {
                    powered = true;

                    if ((*it)[1].str() != state) {
                        return std::nullopt;
                    }
                }
            }

            if (!state.empty() && !powered) {
                return std::nullopt;
            }
        }

        if (!sized ||
            (!state.empty() && block.find("state " + std::string(state)) == std::string::npos)) {
            continue;
        }

        if (secondary) {
            return std::nullopt;
        }

        secondary = ids[i].second;
    }

    if (!secondary) {
        return std::nullopt;
    }

    if (provider_only) {
        return secondary;
    }

    static const std::regex window_header(R"((?:^|\n)\s*Window #\d+)");
    std::vector<std::size_t> positions;

    for (auto it = std::sregex_iterator(windows.begin(), windows.end(), window_header);
         it != std::sregex_iterator(); ++it) {
        positions.push_back(static_cast<std::size_t>(it->position()));
    }

    const std::regex matching_id("mDisplayId=" + std::to_string(*secondary) + R"((?:\D|$))");

    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto end = i + 1 < positions.size() ? positions[i + 1] : windows.size();
        const auto block = windows.substr(positions[i], end - positions[i]);

        if (block.find(component) != std::string::npos &&
            block.find("isOnScreen=true") != std::string::npos &&
            std::regex_search(block, matching_id)) {
            return secondary;
        }
    }

    return std::nullopt;
}

static constexpr std::string_view secondary_home =
        "com.qinggan.app.launcher/com.qinggan.secondlauncher.activity.SecondMainActivity";

static std::optional<unsigned> bound_secondary_home(const std::optional<AndroidDisplayRoles> &roles,
                                                    const std::string &windows,
                                                    std::string_view holder) {
    if (!roles || windows.size() > 128 * 1024) {
        return std::nullopt;
    }

    const auto expected = "mDisplayId=" + std::to_string(roles->secondary);
    std::istringstream input(windows);
    std::string line;
    bool selected = false, matched = false, visible = false, display = false, owner = false,
         uid = false;
    std::string package;

    while (std::getline(input, line)) {
        line.erase(0, line.find_first_not_of(" \t"));
        std::istringstream words(line);
        std::string token;

        if (line.starts_with("Window #")) {
            selected = false;
            std::string index, hash, user, title;

            if (!(words >> token >> index >> hash >> user >> title) ||
                !hash.starts_with("Window{") || hash.size() == 7 || user != "u0" ||
                !title.ends_with("}:") || (words >> token) || index.size() < 2 ||
                index.find_first_not_of("0123456789", 1) != index.npos) {
                continue;
            }

            title.resize(title.size() - 2);

            if (title != (holder.empty() ? secondary_home : holder)) {
                continue;
            }

            if (matched) {
                return std::nullopt;
            }

            package = "package=" + title.substr(0, title.find('/'));
            selected = matched = true;
        } else if (selected) {
            while (words >> token) {
                if (token.starts_with("mDisplayId=")) {
                    if (display || token != expected) {
                        return std::nullopt;
                    }

                    display = true;
                } else if (token.starts_with("isOnScreen=")) {
                    if (visible || token != "isOnScreen=true") {
                        return std::nullopt;
                    }

                    visible = true;
                } else if (token.starts_with("package=")) {
                    if (owner || token != package) {
                        return std::nullopt;
                    }

                    owner = true;
                } else if (token.starts_with("mOwnerUid=")) {
                    if (uid || token.size() == 10 ||
                        token.find_first_not_of("0123456789", 10) != token.npos) {
                        return std::nullopt;
                    }

                    uid = true;
                } else if ((token.starts_with("mDrawState=") && token != "mDrawState=HAS_DRAWN") ||
                           (line.starts_with("Surface:") && token == "shown=false")) {
                    return std::nullopt;
                }
            }
        }
    }

    return display && visible && owner && uid ? std::optional{roles->secondary} : std::nullopt;
}

std::optional<unsigned> api28_secondary_display(const Screen &expected, const std::string &displays,
                                                const std::string &windows,
                                                std::string_view holder) {
    const auto id = secondary_display_for(expected, displays, windows, secondary_home);

    return id || holder.empty() ? id : secondary_display_for(expected, displays, windows, holder);
}

std::optional<unsigned> passion_secondary_display_ready(const Screen &expected,
                                                        const std::string &displays,
                                                        const std::string &windows,
                                                        std::string_view holder) {
    auto id = secondary_display_for(expected, displays, windows, passion_secondary);

    if (!id && !holder.empty()) {
        id = secondary_display_for(expected, displays, windows, holder);
    }

    return id && *id == 1 ? id : std::nullopt;
}

bool passion_secondary_provider_ready(const Screen &expected, const std::string &displays) {
    const auto id = secondary_display_for(expected, displays, "", passion_secondary, true);

    return id && *id == 1;
}

bool passion_secondary_provider_preserves_readiness(const Screen &expected,
                                                    const std::string &displays,
                                                    const std::string &established_boot,
                                                    const std::string &current_boot) {
    // LogicalDisplay applies WindowManager geometry overrides, but its power state comes from the
    // base device. Availability therefore checks physical identity/geometry only; the fresh power
    // watch owns ON/OFF admission.
    return android_boot_id_valid(current_boot) && established_boot == current_boot &&
           secondary_display_for(expected, displays, "", passion_secondary, true, "", true) == 1;
}

Json passion_display_readiness_diagnostic(const Screen &expected, const std::string &displays,
                                          const std::string &established_boot,
                                          const std::string &current_boot) {
    auto result = host_lifecycle_receipt();
    const bool valid = android_boot_id_valid(current_boot),
               match = valid && established_boot == current_boot;
    const bool on = secondary_display_for(expected, displays, "", passion_secondary, true, "ON",
                                          true) == 1,
               off = secondary_display_for(expected, displays, "", passion_secondary, true, "OFF",
                                           true) == 1;
    const bool physical = secondary_display_for(expected, displays, "", passion_secondary, true, "",
                                                true) == 1;
    static const std::regex header(R"((?:^|\n)[ \t]*Display 1:\r?(?:\n|$))"),
            next(R"(\n(?:[ \t]*Display \d+:|[A-Z][^\n]*))");
    std::smatch found, following;
    std::string block;

    if (std::regex_search(displays, found, header)) {
        const auto begin = static_cast<std::size_t>(found.position());
        const auto tail = displays.substr(begin + found.length());
        const auto length = found.length() +
                            (std::regex_search(tail, following, next)
                                     ? static_cast<std::size_t>(following.position())
                                     : tail.size());
        block = displays.substr(begin, length);
    }

    result.update({{"schema", 1},
                   {"reason", !valid                     ? "invalid_current_boot"
                              : established_boot.empty() ? "missing_established_boot"
                              : !match                   ? "boot_changed"
                              : block.empty()            ? "secondary_missing"
                              : !physical                ? "canonical_provider_rejected"
                                                         : "accepted"},
                   {"fresh_observation", true},
                   {"current_boot_id", current_boot},
                   {"established_boot_id", established_boot},
                   {"current_boot_valid", valid},
                   {"boot_match", match},
                   {"canonical_on", on},
                   {"canonical_off", off},
                   {"canonical_physical", physical},
                   {"expected_size", {expected.width, expected.height}},
                   {"logical_display_1_present", !block.empty()},
                   {"full_observation_bytes", displays.size()},
                   {"logical_block_bytes", block.size()},
                   {"raw", block.substr(0, 4096)},
                   {"raw_maximum_bytes", 4096},
                   {"raw_truncated", block.size() > 4096}});

    return result;
}

constexpr unsigned oem_status_bar_height = 50;

bool oem_status_bars_ready(const AndroidMultimediaScreens &screens, std::string_view windows,
                           unsigned secondary_display_id) {
    if (!secondary_display_id || windows.size() > 128 * 1024) {
        return false;
    }

    const std::string text(windows);
    const std::array widths{screens.primary.width, screens.secondary.width};
    const std::regex header(R"((?:^|\n)\s*Window #\d+[^\n]*StatusBar([12])\}?:[^\n]*\n)");
    std::array<bool, 2> ready{};
    const std::regex any_window(R"((?:^|\n)\s*Window #\d+)");

    for (auto it = std::sregex_iterator(text.begin(), text.end(), header);
         it != std::sregex_iterator(); ++it) {
        auto slot = std::stoul((*it)[1].str()) - 1;
        auto begin = std::size_t(it->position());
        auto tail = text.substr(begin + it->length());
        std::smatch next;
        auto block = text.substr(begin, it->length() + (std::regex_search(tail, next, any_window)
                                                                ? std::size_t(next.position())
                                                                : tail.size()));
        const std::regex id("mDisplayId=" + std::to_string(slot ? secondary_display_id : 0) +
                            R"((?:\D|$))");
        ready[slot] = block.find("package=com.qinggan.systemui ") != std::string::npos &&
                      block.find("isOnScreen=true") != std::string::npos &&
                      block.find("mFrame=[0,0][" + std::to_string(widths[slot]) + "," +
                                 std::to_string(oem_status_bar_height) + "]") !=
                              std::string::npos &&
                      std::regex_search(block, id);
    }

    return ready[0] && ready[1];
}

Json oem_status_bars_delivery(const AndroidMultimediaScreens &screens,
                              unsigned secondary_display_id) {
    Json delivery{{"status", "both_OEM_bars_visible"},
                  {"primary_display_id", 0},
                  {"secondary_display_id", secondary_display_id},
                  {"source", "com.qinggan.systemui; exact visible windows"}};

    if (screens.primary.width == screens.secondary.width) {
        delivery["bar_size"] = {screens.primary.width, oem_status_bar_height};
    }

    return delivery;
}

Json android_displays_delivery(const AndroidMultimediaScreens &screens,
                               unsigned secondary_display_id) {
    return {{"status", "both_guest_displays_ready"},
            {"secondary_display_id", secondary_display_id},
            {"size", screens.extent()},
            {"source", "matching visible secondary launcher and display geometry"}};
}

AndroidDisplayObservation::AndroidDisplayObservation(const Json &spec, bool passion,
                                                     const Screen &secondary,
                                                     const std::string &displays)
    : secondary_(secondary), displays_(displays), passion_(passion),
      strict_(!passion_ && spec.value("api", 0) == 30) {
    if (strict_) {
        rear_ = find_screen(android_screens(spec.at("screens")), "rear");
        roles_ = android_display_roles(secondary_, rear_, displays_);
    }
}

std::optional<unsigned> AndroidDisplayObservation::visible(const std::string &windows,
                                                           std::string_view holder) const {
    if (strict_) {
        return bound_secondary_home(roles_, windows, holder);
    }

    return passion_ ? passion_secondary_display_ready(secondary_, displays_, windows, holder)
                    : api28_secondary_display(secondary_, displays_, windows, holder);
}

bool AndroidDisplayObservation::needs_confirmation(bool ready, const Json &android) const {
    if (!roles_) {
        return false;
    }

    const auto previous = android.value("displays", Json::object());

    return !ready || previous.value("secondary_display_id", 0u) != roles_->secondary ||
           previous.value("rear_display_id", 0u) != roles_->rear.value_or(0);
}

bool AndroidDisplayObservation::confirmed(const std::string &after) const {
    return roles_ && android_display_roles(secondary_, rear_, after) == roles_;
}

Json AndroidDisplayObservation::delivery(const AndroidMultimediaScreens &screens,
                                         unsigned secondary) const {
    auto result = android_displays_delivery(screens, secondary);

    if (roles_ && roles_->rear) {
        result["rear_display_id"] = *roles_->rear;
    }

    return result;
}

bool multimedia_canvas_ready(const Json &record, const std::array<std::int64_t, 2> &extent) {
    if (!record.is_object() || record.value("schema", 0) != 1 ||
        record.value("source", std::string{}) != "own-window-instrumentation" ||
        record.value("bundle_identifier", std::string{}) != "com.voyemu.emulator") {
        return false;
    }

    const auto scale = record.value("backing_scale", 0.0);

    if (!std::isfinite(scale) || scale <= 0 || scale > 4) {
        return false;
    }

    auto dimensions = [&](const Json &rect, std::size_t width, std::size_t height) {
        return rect.is_array() && rect.size() > height && rect[width].is_number() &&
               rect[height].is_number() &&
               std::abs(rect[width].get<double>() * scale - static_cast<double>(extent[0])) < .5 &&
               std::abs(rect[height].get<double>() * scale - static_cast<double>(extent[1])) < .5;
    };

    if (!record.contains("content_points") || !dimensions(record.at("content_points"), 0, 1) ||
        !record.contains("content_subviews") || !record.at("content_subviews").is_array()) {
        return false;
    }

    unsigned matched = 0;

    for (const auto &child : record.at("content_subviews")) {
        if (child.is_object() && child.value("class", std::string{}) == "EmuGLViewWithMetal") {
            auto full_rect = [&](const Json &rect) {
                return rect.is_array() && rect.size() == 4 && rect[0].is_number() &&
                       rect[1].is_number() && std::abs(rect[0].get<double>() * scale) < .5 &&
                       std::abs(rect[1].get<double>() * scale) < .5 && dimensions(rect, 2, 3);
            };

            if (!child.contains("frame_points") || !child.contains("bounds_points") ||
                !full_rect(child.at("frame_points")) || !full_rect(child.at("bounds_points"))) {
                return false;
            }

            ++matched;
        }
    }

    return matched == 1;
}

// The single component line of a resolve-activity --brief reply, expanded; with a package, only a
// component of that package.
static std::optional<std::string> brief_component(std::string_view response,
                                                  std::string_view package) {
    if (response.size() > 8192) {
        return std::nullopt;
    }

    static const std::regex shape(R"(^[A-Za-z0-9_.]+/[A-Za-z0-9_.$]+$)");
    std::istringstream lines{std::string(response)};
    std::string line;
    std::optional<std::string> found;

    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        if (!std::regex_match(line, shape)) {
            continue;
        }

        const auto slash = line.find('/');
        const auto owner = line.substr(0, slash);

        if (found || (!package.empty() && owner != package)) {
            return std::nullopt;
        }

        if (line[slash + 1] == '.') {
            line.insert(slash + 1, owner);
        }

        found = line;
    }

    return found;
}

std::optional<std::string> resolved_home_component(std::string_view response,
                                                   std::string_view package) {
    return package.empty() ? std::nullopt : brief_component(response, package);
}

std::optional<std::string> selected_home_component(std::string_view response) {
    auto component = brief_component(response, {});

    // The resolver of the android package offers a choice; FallbackHome runs before the user
    // unlocks. Neither is a HOME that Android selected.
    if (component && (component->starts_with("android/") ||
                      *component == "com.android.settings/com.android.settings.FallbackHome")) {
        return std::nullopt;
    }

    return component;
}

bool primary_home_visible(std::string_view windows, std::string_view component) {
    if (windows.size() > 128 * 1024 || component.empty()) {
        return false;
    }

    const std::string text(windows);
    const std::regex header(R"((?:^|\n)\s*Window #\d+)");
    std::vector<std::size_t> starts;

    for (auto it = std::sregex_iterator(text.begin(), text.end(), header);
         it != std::sregex_iterator(); ++it) {
        starts.push_back(it->position());
    }

    static const std::regex primary(R"(mDisplayId=0(?:\D|$))");

    for (std::size_t i = 0; i < starts.size(); ++i) {
        auto block = text.substr(starts[i],
                                 (i + 1 < starts.size() ? starts[i + 1] : text.size()) - starts[i]);

        if (block.find(component) != std::string::npos &&
            block.find("isOnScreen=true") != std::string::npos &&
            std::regex_search(block, primary)) {
            return true;
        }
    }

    return false;
}

bool home_component_declared(std::string_view candidates, std::string_view component,
                             std::string_view package) {
    const auto requested = resolved_home_component(component, package);

    if (candidates.size() > 65536 || !requested) {
        return false;
    }

    std::istringstream lines{std::string(candidates)};
    std::string line;

    while (std::getline(lines, line)) {
        const auto first = line.find_first_not_of(" \t");

        if (first != std::string::npos &&
            resolved_home_component(std::string_view(line).substr(first), package) == requested) {
            return true;
        }
    }

    return false;
}

std::vector<std::string> primary_home_start_command(const std::string &component) {
    // The OEM package declares two HOME activities. Select the already verified
    // primary component and its HOME stack; am start adds NEW_TASK itself.
    // Do not set --display: Android 9 can select a STANDARD fullscreen stack
    // before checking the HOME type. HOME naturally targets the default display.
    return {"shell",
            "am",
            "start",
            "--user",
            "0",
            "--activityType",
            "2",
            "-a",
            "android.intent.action.MAIN",
            "-c",
            "android.intent.category.HOME",
            "-n",
            component};
}

Json home_start_result(const ProcessResult &result, const std::vector<std::string> &secrets) {
    const auto text = std::string_view(result.output).substr(0, 8192);
    std::string category = "none";

    for (const auto &entry : std::vector<std::pair<std::string_view, std::string_view>>{
                 {"SecurityException", "security"},
                 {"Permission Denial", "permission"},
                 {"Error type 3", "activity_missing"},
                 {"Error: Activity not started", "activity_not_started"},
                 {"Error:", "activity_error"},
                 {"Exception", "exception"},
                 {"Error", "unknown_error"}}) {
        if (text.find(entry.first) != std::string_view::npos) {
            category = entry.second;
            break;
        }
    }

    std::string exception_class = "none", failure_category = "none";

    if (text.find("Exception") != std::string_view::npos) {
        exception_class = "unknown";

        for (const char *name :
             {"SecurityException", "IllegalArgumentException", "IllegalStateException",
              "NullPointerException", "RemoteException", "DeadObjectException",
              "ActivityNotFoundException", "RuntimeException"}) {
            if (text.find(name) != std::string_view::npos) {
                exception_class = name;
                break;
            }
        }
    }

    if (text.find("Permission Denial") != std::string_view::npos ||
        exception_class == "SecurityException") {
        failure_category = "permission_denial";
    } else if (text.find("Error type 3") != std::string_view::npos ||
               text.find("does not exist") != std::string_view::npos ||
               text.find("unable to resolve Intent") != std::string_view::npos ||
               exception_class == "ActivityNotFoundException") {
        failure_category = "activity_not_found";
    } else if (text.find("Invalid display") != std::string_view::npos ||
               text.find("invalid display") != std::string_view::npos ||
               text.find("does not have a valid display") != std::string_view::npos ||
               text.find("Display does not exist") != std::string_view::npos) {
        failure_category = "unknown_display";
    } else if (text.find("Activity manager has not been initialized") != std::string_view::npos ||
               text.find("Can't find service: activity") != std::string_view::npos ||
               text.find("System not ready") != std::string_view::npos ||
               exception_class == "DeadObjectException") {
        failure_category = "service_not_ready";
    }

    std::string exception_detail;

    if (exception_class != "none" && exception_class != "unknown") {
        std::istringstream lines{std::string(text)};
        std::string line;

        while (std::getline(lines, line)) {
            const auto name = line.find(exception_class);

            if (name == std::string::npos) {
                continue;
            }

            const auto end = name + exception_class.size();

            if (end >= line.size() || line[end] != ':') {
                continue;
            }

            auto detail = line.substr(end + 1);
            auto cut = detail.size();

            for (const char *marker : {"Intent", "extras", "\tat ", " at android.", " at com."}) {
                const auto pos = detail.find(marker);

                if (pos != std::string::npos) {
                    cut = std::min(cut, pos);
                }
            }

            const bool clipped = cut < detail.size() ||
                                 (lines.eof() && text.size() < result.output.size());
            detail = redact_diagnostic_text(detail.substr(0, cut), secrets, clipped);

            for (char &ch : detail) {
                if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126) {
                    ch = ' ';
                }
            }

            const auto first = detail.find_first_not_of(' ');

            if (first != std::string::npos) {
                exception_detail = detail.substr(first, 192);
            }

            break;
        }
    }

    Json exception_frames = Json::array();

    if (exception_class != "none" && exception_class != "unknown") {
        // A finite Java frame projection, never a raw stack trace or pathname.
        static const std::regex frame(
                R"(^[ \t]*at ((?:android|com\.android|java|javax|dalvik)\.[A-Za-z_$][A-Za-z0-9_.$]*\.[A-Za-z_$<>][A-Za-z0-9_$<>]*)\(([A-Za-z_$][A-Za-z0-9_$]*\.java):([0-9]{1,7})\)[ \t]*$)");
        std::istringstream lines{std::string(text)};
        std::string line;
        std::smatch match;

        while (exception_frames.size() < 8 && std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            if (line.size() > 512 || !std::regex_match(line, match, frame)) {
                continue;
            }

            const auto method = match[1].str(), source = match[2].str();

            if (redact_diagnostic_text(method, secrets) != method ||
                redact_diagnostic_text(source, secrets) != source) {
                continue;
            }

            exception_frames.push_back(
                    {{"method", method}, {"source", source}, {"line", std::stoul(match[3].str())}});
        }
    }

    if (category == "none" && result.output.find("Error") != std::string::npos) {
        category = "unknown_error";
    }

    const auto reason = result.timed_out     ? "timeout"
                        : result.exit_code   ? "command_exit"
                        : category != "none" ? "activity_error"
                                             : "accepted";

    return {{"reason", reason},
            {"exit_code", result.exit_code},
            {"timed_out", result.timed_out},
            {"activity_manager", category},
            {"exception_class", exception_class},
            {"failure_category", failure_category},
            {"exception_detail", exception_detail},
            {"exception_frames", exception_frames}};
}

void record_home_start(Json &android, const ProcessResult &result,
                       const std::vector<std::string> &secrets) {
    const auto receipt = home_start_result(result, secrets);

    android["home_start"] = receipt;

    if (receipt.at("reason") != "accepted" && !android.contains("home_start_failure")) {
        android["home_start_failure"] = receipt;
    }
}

void clear_android_camera_delivery(Json &android) {
    android.erase("camera_package");
    android.erase("prepared_packages");
}

void clear_android_home_delivery(Json &android) {
    for (const char *key : {"home", "ui_observer", "home_start", "home_start_failure"}) {
        android.erase(key);
    }
}

bool Session::ensure_android_home() {
    if (primary_home_ready_ || !android_spec_.contains("home")) {
        return true;
    }

    // The machine keeps the HOME it holds: preparation persists the firmware HOME and the user may
    // select another one. The session never reassigns it and waits for the one Android resolves.
    const auto current =
            adb({"shell", "cmd", "package", "resolve-activity", "--brief", "--user", "0", "-a",
                 "android.intent.action.MAIN", "-c", "android.intent.category.HOME"},
                2500);
    const auto component = current.exit_code || current.timed_out
                                   ? std::nullopt
                                   : selected_home_component(current.output);

    if (!component) {
        deliveries_["android"]["home"] = {{"status", "not_selected"}};

        return false;
    }

    auto windows = adb({"shell", "dumpsys", "window", "windows"}, 2500);

    if (windows.exit_code || windows.timed_out) {
        throw VoyemuError("HOME_WINDOW", "HOME observation unavailable");
    }

    if (!primary_home_visible(windows.output, *component)) {
        auto start = adb(primary_home_start_command(*component), 2500);
        record_home_start(deliveries_["android"], start, diagnostic_secrets());

        if (deliveries_["android"]["home_start"].at("reason") != "accepted") {
            throw VoyemuError("HOME_START", "selected HOME did not start " +
                                                    deliveries_["android"]["home_start"].dump());
        }

        return false;
    }

    primary_home_ready_ = true;
    deliveries_["android"]["home"] = {
            {"status", "visible_on_primary"}, {"component", *component}, {"display_id", 0}};

    return true;
}

void Session::prepare_android_displays() {
    const bool multiple = android_spec_.contains("features") &&
                          android_spec_["features"].value("MultiDisplay", std::string{}) == "on";

    if ((primary_home_ready_ || !android_spec_.contains("home")) && !multiple) {
        return;
    }

    // State and wheel delivery keep their own cadence; only expensive display observations wait.
    if (android_displays_ready_ && std::chrono::steady_clock::now() < next_display_observation_) {
        return;
    }

    auto pending = [&] {
        if (android_displays_ready_) {
            android_display_activated_ = false;
            android_canvas_refreshed_ = false;
        }

        android_displays_ready_ = false;
        deliveries_["android"].erase("displays");
        deliveries_["android"].erase("host_canvas");
        deliveries_["android"].erase("systemui");
    };

    if (!android_boot_completed_) {
        const auto boot = adb({"shell", "getprop", "sys.boot_completed"}, 1500);

        if (boot.exit_code || boot.timed_out || boot.output.find('1') == std::string::npos) {
            pending();

            return;
        }

        android_boot_completed_ = true;
    }

    const bool passion = passion_presentation(android_spec_);
    const auto screens =
            multiple ? std::optional{android_multimedia_screens(android_spec_.at("screens"))}
                     : std::nullopt;

    if (passion && screens) {
        const auto provider = adb({"shell", "dumpsys", "display"}, 2500);

        if (provider.exit_code || provider.timed_out) {
            throw VoyemuError("ANDROID_DISPLAY", "Passion provider observation unavailable");
        }

        // Initial bootstrap proves visible presentation; later foreground and power changes do not
        // remove the device. Keep established readiness on this first fresh sameboot physical
        // observation, before any window recheck.
        if (android_displays_ready_) {
            const auto established_boot = deliveries_["android"]
                                                  .value("displays", Json::object())
                                                  .value("boot_id", std::string{});

            if (!passion_secondary_provider_preserves_readiness(screens->secondary, provider.output,
                                                                established_boot,
                                                                android_transport_boot_)) {
                try {
                    deliveries_["android"]["display_readiness_rejection"] =
                            passion_display_readiness_diagnostic(screens->secondary,
                                                                 provider.output, established_boot,
                                                                 android_transport_boot_);
                } catch (...) { /* Ignored: retain existing rejection behavior if diagnostics are
                                   unavailable. */
                }

                pending();

                return;
            }

            next_display_observation_ = std::chrono::steady_clock::now() + std::chrono::seconds(3);

            return;
        }

        if (!passion_secondary_provider_ready(screens->secondary, provider.output)) {
            pending();

            if (std::chrono::steady_clock::now() >= next_display_activation_) {
                next_display_activation_ = std::chrono::steady_clock::now() +
                                           std::chrono::seconds(2);
                const auto wake =
                        adb({"shell", "am", "broadcast", "--user", "0", "--receiver-foreground",
                             "-a", "com.android.emulator.multidisplay.START", "-n",
                             "com.android.emulator.multidisplay/.MultiDisplayServiceReceiver"},
                            30000);

                if (wake.exit_code || wake.timed_out ||
                    wake.output.find("Broadcast completed: result=") == std::string::npos) {
                    throw VoyemuError("ANDROID_DISPLAY",
                                      "Passion SDK provider wake unacknowledged");
                }
            }

            return;
        }
    }

    if (passion && deliveries_["android"]
                                   .value("startup_services", Json::object())
                                   .value("boot_id", std::string{}) != android_boot_nonce_) {
        for (const auto *component :
             {"com.android.car/.CarService", "com.mega.nexus.server/.BootService",
              "com.mega.car/.MegaCarService", "com.voyah.coreservice/.CoreService"}) {
            const auto started = adb({"shell", "am", "startservice", "-n", component}, 10000);

            if (started.exit_code || started.timed_out ||
                started.output.find("Error") != std::string::npos) {
                throw VoyemuError("PASSION_STARTUP",
                                  "ordinary service start failed: " + std::string(component));
            }
        }

        deliveries_["android"]["startup_services"] = {
                {"status", "submitted"}, {"boot_id", android_boot_nonce_}, {"mode", "service"}};
    }

    if (!ensure_android_home() || !screens) {
        return;
    }

    if (android_spec_.contains("systemui_adapter") &&
        android_spec_["systemui_adapter"].at("component").get<std::string>() !=
                "com.qinggan.systemui/.SystemUIService") {
        throw VoyemuError("ANDROID_SYSTEMUI", "invalid owned component");
    }

    // Observe before activating: restored guests and a late host canvas may already be ready.
    const auto display = adb({"shell", "dumpsys", "display"}, 2500);
    const auto windows = adb({"shell", "dumpsys", "window", "windows"}, 2500);

    if (display.exit_code || display.timed_out || windows.exit_code || windows.timed_out) {
        pending();
        throw VoyemuError("ANDROID_DISPLAY", "secondary verification unavailable");
    }

    const AndroidDisplayObservation observation(android_spec_, passion, screens->secondary,
                                                display.output);
    auto display_id = observation.visible(windows.output);

    // As for the primary HOME, the activity that holds the secondary HOME role after a reboot is
    // ready on the secondary display, not only the stock one.
    if (!display_id) {
        const auto holder =
                adb({"shell", "cmd", "package", "resolve-activity", "--brief", "--user", "0", "-a",
                     "android.intent.action.MAIN", "-c", "android.intent.category.SECONDARY_HOME"},
                    2500);
        const auto component = holder.exit_code || holder.timed_out
                                       ? std::nullopt
                                       : selected_home_component(holder.output);

        if (component) {
            display_id = observation.visible(windows.output, *component);
        }
    }

    if (!display_id || (android_spec_.contains("systemui_adapter") &&
                        !oem_status_bars_ready(*screens, windows.output, *display_id))) {
        pending();
        const auto now = std::chrono::steady_clock::now();

        if (!android_display_activated_ && now >= next_display_activation_) {
            next_display_activation_ = now + std::chrono::seconds(2);

            if (!passion) {
                auto command = android_multidisplay_wake_command();
                command.insert(command.begin(), "shell");
                const auto wake = adb(command, 2500);

                if (wake.timed_out) {
                    throw VoyemuError("ANDROID_DISPLAY", "secondary provider wake timed out");
                }

                if (wake.exit_code != 0) {
                    throw VoyemuError("ANDROID_DISPLAY", "secondary provider wake exit=" +
                                                                 std::to_string(wake.exit_code));
                }

                if (!android_multidisplay_wake_acknowledged(wake.output)) {
                    throw VoyemuError("ANDROID_DISPLAY",
                                      "secondary provider wake acknowledgement missing");
                }
            }

            const auto service = adb({"shell", "am", "startservice", "-n",
                                      "com.voyemu/com.voyemu.output.SecondScreenService"},
                                     2500);

            if (service.exit_code || service.timed_out ||
                service.output.find("Error") != std::string::npos) {
                throw VoyemuError("ANDROID_DISPLAY", "secondary launcher bootstrap failed");
            }

            if (android_spec_.contains("systemui_adapter")) {
                const auto bar = adb({"shell", "am", "startservice", "-n",
                                      "com.qinggan.systemui/.SystemUIService"},
                                     2500);

                if (bar.exit_code || bar.timed_out ||
                    bar.output.find("Error") != std::string::npos) {
                    throw VoyemuError("ANDROID_SYSTEMUI", "OEM service start failed");
                }
            }

            android_display_activated_ = true;
        }

        return;
    }

    if (android_spec_.contains("systemui_adapter")) {
        deliveries_["android"]["systemui"] = oem_status_bars_delivery(*screens, *display_id);
    }

    if (!android_host_canvas_ready(*screens, pending)) {
        return;
    }

    // The window and canvas observations can straddle provider recreation. Fence a new
    // admission or reassignment without adding a second dump to steady-state observations.
    if (observation.needs_confirmation(android_displays_ready_, deliveries_["android"])) {
        const auto after = adb({"shell", "dumpsys", "display"}, 2500);

        if (after.exit_code || after.timed_out || !observation.confirmed(after.output)) {
            pending();

            return;
        }
    }

    // Three seconds separates watchdog observations; scheduling below wakes at this independent
    // deadline.
    next_display_observation_ = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    android_displays_ready_ = true;
    deliveries_["android"]["displays"] = observation.delivery(*screens, *display_id);

    if (passion && secondary_display_for(screens->secondary, display.output, "", passion_secondary,
                                         true, "", true) == 1) {
        deliveries_["android"]["displays"]["boot_id"] = android_transport_boot_;
    }
}
} // namespace voyemu

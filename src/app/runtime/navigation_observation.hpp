#pragma once
#include "can_observation.hpp"
#include "error.hpp"
#include "navigation_exchange.hpp"
#include <map>
#include <set>

namespace voyemu {
// A pull is a fresh snapshot, not a continuation of the public event cursor.
inline Json navigation_history(const CanGuestIdentity &identity, int timeout_ms,
                               const CanGuestRunner &run, const Json &epoch,
                               const std::function<Json()> &current,
                               const NavigationRead &read_frame = {}) {
    const Json query{{"schema", 1}, {"limit", 8}, {"navigation", true}};
    auto history = collect_ipk_history(query, identity, timeout_ms, run, read_frame);

    if (!history.contains("navigation") || !epoch.value("cluster_alive", false) ||
        current() != epoch) {
        throw VoyemuError("CAN_STALE", "navigation epoch changed during pull");
    }

    history.update(epoch);

    return history;
}

// A matching boot alone does not distinguish restored Android instances.
inline bool navigation_inventory_current(const Json &history, const Json &live,
                                         const Json &descriptor) {
    for (auto key : {"session_id", "android_incarnation", "cluster_incarnation",
                     "guest_nonce_sha256", "graphics_incarnations_sha256"}) {
        if (!live.contains(key) || !live.at(key).is_string() || live.at(key) == "" ||
            !history.contains(key) || history.at(key) != live.at(key)) {
            return false;
        }
    }

    for (auto key : {"android_pid", "android_generation", "cluster_pid", "cluster_generation",
                     "serial_port", "grpc_port"}) {
        if (!live.contains(key) || !live.at(key).is_number_integer() || live.at(key) <= 0 ||
            !history.contains(key) || history.at(key) != live.at(key)) {
            return false;
        }
    }

    return history.at("cluster_alive") == true && live.at("cluster_alive") == true &&
           live.at("cluster_pid") > 1 && live.at("android_pid") > 1 &&
           live.at("boot_id") == history.at("guest_boot_id") &&
           descriptor.at("session_id") == live.at("session_id") &&
           descriptor.at("vm_pid") == live.at("android_pid") &&
           descriptor.at("serial_port") == live.at("serial_port") &&
           descriptor.at("grpc_port") == live.at("grpc_port");
}

inline std::uint64_t navigation_owner_start(std::string_view text,
                                            const media::NavigationSurface &surface) {
    const auto prefix = "owner " + std::to_string(surface.owner_pid) + " ";
    const auto identity = prefix + std::to_string(surface.owner_uid) + " start_ticks ";
    std::uint64_t ticks{};

    while (!text.empty()) {
        const auto end = text.find('\n');

        if (end == text.npos) {
            return 0;
        }

        const auto line = text.substr(0, end);
        text.remove_prefix(end + 1);

        if (line.starts_with(prefix)) {
            if (ticks || !line.starts_with(identity)) {
                return 0;
            }

            const auto last = line.data() + line.size();
            const auto parsed = std::from_chars(line.data() + identity.size(), last, ticks);

            if (parsed.ec != std::errc{} || parsed.ptr != last || !ticks) {
                return 0;
            }
        }
    }

    return ticks;
}

// The framework reports the device, unique ID, primary, base and override
// separately. Never join fields across two virtual displays or infer the
// layer stack from displayId. The compositor record is a separate source.
struct NavigationOutput {
    media::NavigationSurface surface;
    NavigationExchange exchange;
    std::uint64_t subscriber_start{};
    unsigned width{}, height{};
    bool operator==(const NavigationOutput &) const = default;
};

inline std::optional<NavigationOutput>
navigation_output(const Json &events, const Json &link, std::string_view local,
                  std::string_view layers, std::string_view windows, std::string_view displays,
                  std::string_view owners, std::string &reason) {
    if (local.empty() || link.at("state") != "connected") {
        reason = "revoked.inactive";

        return {};
    }

    reason = "observation.surfaceflinger";
    auto line = [](std::string_view &text) {
        const auto end = text.find('\n');

        if (end == text.npos) {
            return std::string_view{};
        }

        auto row = text.substr(0, end);
        text.remove_prefix(end + 1);
        row.remove_prefix(std::min(row.size(), row.find_first_not_of(" \t")));

        return row;
    };
    auto header = line(layers);
    auto field = line(layers);
    std::string_view child;

    if (!layers.empty()) {
        // Only the ordered SurfaceView + Activity pair on one stack is unambiguous.
        constexpr std::string_view queue = "+ BufferQueueLayer (";
        const auto parent = line(layers);
        const auto parent_field = line(layers);

        if (!header.starts_with("+ BufferQueueLayer (SurfaceView - ") || !header.ends_with(')') ||
            !parent.starts_with(queue) || field != parent_field) {
            return {};
        }

        child = header.substr(queue.size(), header.size() - queue.size() - 1);
        header = parent;
    }

    if (!(header.starts_with("+ BufferQueueLayer (") ||
          header.starts_with("+ BufferStateLayer (")) ||
        !header.ends_with(')') || !field.starts_with("layerStack=") || !layers.empty()) {
        return {};
    }

    field.remove_prefix(11);
    field.remove_prefix(std::min(field.size(), field.find_first_not_of(' ')));
    unsigned stack{};

    if (field.empty() || !navigation_number("stack=" + std::string(field), "stack=", stack) ||
        !stack || field != std::to_string(stack)) {
        return {};
    }

    const auto name = header.find('(') + 1;
    reason = "observation.window";
    auto candidate = media::navigation_candidate(
            windows, std::string(header.substr(name, header.size() - name - 1)) + "\n", child);

    if (!candidate) {
        return {};
    }

    auto &s = *candidate;
    s.window += " stack=" + std::to_string(stack);
    reason = "revoked.exchange";
    auto x = navigation_exchange(events, link, local, s);

    if (!x) {
        return {};
    }

    reason = "observation.owner";
    media::NavigationSurface subscriber;
    subscriber.owner_pid = x->pid;
    subscriber.owner_uid = x->uid;
    auto start = navigation_owner_start(owners, subscriber);
    s.owner_start = navigation_owner_start(owners, s);

    if (!start || !s.owner_start) {
        return {};
    }

    reason = "observation.display";
    const auto device = line(displays), unique = line(displays), primary = line(displays),
               base = line(displays), override_info = line(displays);
    const auto uid = std::to_string(x->uid);
    const auto owner = ", owner com.qinggan.canbus.service (uid " + uid + "), ";
    const auto id = "virtual:com.qinggan.canbus.service," + uid + ",Cluster-Navi-Display,";

    if (!displays.empty() || !unique.starts_with("mUniqueId=" + id) ||
        primary != "mPrimaryDisplayDevice=Cluster-Navi-Display") {
        return {};
    }

    const auto identifier = std::string(unique.substr(10));
    const auto index = identifier.substr(id.size());

    if (index.empty() || index.size() > 10 || index.find_first_not_of("0123456789") != index.npos) {
        return {};
    }

    // displayId can be recycled. Carry the device incarnation into the IPC key too.
    s.window += " vd=" + index;
    const auto prefix = "DisplayDeviceInfo{\"Cluster-Navi-Display\": uniqueId=\"" + identifier +
                        "\", ";
    auto has = [](std::string_view row, std::string_view token) {
        const auto pos = row.find(token);

        return pos != row.npos && pos == row.rfind(token);
    };
    unsigned width{}, height{};

    if (!device.starts_with(prefix) || !device.ends_with('}') || !has(device, owner) ||
        !has(device, ", FLAG_PRIVATE,") || !has(device, ", FLAG_OWN_CONTENT_ONLY}") ||
        !has(device, ", rotation 0, type VIRTUAL,") || !has(device, ", state ON,") ||
        !navigation_number(device, prefix, width) || !width) {
        return {};
    }

    auto dimensions = device.substr(prefix.size());
    dimensions = dimensions.substr(0, dimensions.find(','));

    if (!navigation_number(dimensions, " x ", height) || !height ||
        dimensions != std::to_string(width) + " x " + std::to_string(height)) {
        return {};
    }

    const auto info = "DisplayInfo{\"Cluster-Navi-Display\", displayId " +
                      std::to_string(s.logical_display) + ", FLAG_PRIVATE, real " +
                      std::string(dimensions) + ", ";
    auto valid = [&](std::string_view row, std::string_view key) {
        return row.starts_with(std::string(key) + info) && row.ends_with('}') && has(row, owner) &&
               has(row, ", rotation 0, state ON, type VIRTUAL, uniqueId \"" + identifier + "\",") &&
               has(row, ", layerStack " + std::to_string(stack) + ",") &&
               has(row, ", layerStack ") && has(row, ", owner ") && has(row, ", displayId ");
    };

    if (!valid(base, "mBaseDisplayInfo=") || !valid(override_info, "mOverrideDisplayInfo=")) {
        return {};
    }

    reason.clear();

    return NavigationOutput{s, *x, start, width, height};
}

inline Json navigation_candidate_json(const NavigationOutput &out) {
    const auto &s = out.surface;

    return {{"window", s.window}, {"layer", s.layer},
            {"pid", s.owner_pid}, {"start_ticks", s.owner_start},
            {"uid", s.owner_uid}, {"logical_display", s.logical_display}};
}

// Both rings have already passed the exchange parser. They must also overlap
// exactly, even if additional owner state=1 events displaced the oldest entries.
inline bool navigation_continuity(const Json &before, const Json &after) {
    if (before.empty() || after.empty()) {
        return false;
    }

    const auto start = std::find(before.begin(), before.end(), after.front());

    return start != before.end() &&
           std::distance(start, before.end()) <= static_cast<std::ptrdiff_t>(after.size()) &&
           std::equal(start, before.end(), after.begin());
}

template <class Run, class Read, class After>
Json observe_navigation(const Json &history, Run run, Read read_frame, After after,
                        bool batch = false) {
    auto now = [] {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       media::ReadClock::now().time_since_epoch())
                .count();
    };
    Json samples = Json::array();
    std::string reason;
    Json later;
    auto probe = [&](std::string suffix) {
        auto sample = [&](std::string name, std::string text, auto start) {
            if (text.size() > 16384 || text.find('\0') != text.npos) {
                throw VoyemuError("IPK_ARGUMENT", "invalid navigation sample extent");
            }

            samples.push_back({{"probe", name + suffix},
                               {"start_ns", start},
                               {"end_ns", now()},
                               {"value", text}});

            return text;
        };
        std::set<unsigned> pids;

        for (const auto &entry : history.at("presentation")) {
            unsigned pid{};

            if (navigation_number(entry.get_ref<const std::string &>(), " pid=", pid) && pid &&
                pid <= 4194304 && pids.size() < 16) {
                pids.insert(pid);
            }
        }

        std::string processes = "for p in";

        for (auto pid : pids) {
            processes += " " + std::to_string(pid);
        }

        processes += R"sh(; do
            if IFS= read -r stat 2>/dev/null < /proc/"$p"/stat; then
                set -f
                set -- ${stat##*\) }
                while read -r key uid rest; do
                    if [ "$key" = Uid: ]; then
                        printf 'owner %s %s start_ticks %s\n' "$p" "$uid" "${20:-unavailable}"
                        break
                    fi
                done 2>/dev/null < /proc/"$p"/status
            fi
        done
        true)sh";

        if (pids.empty()) {
            processes = "true";
        }

        std::string windows, displays, owners;

        if (batch) {
            // A single bounded shell per side of the frame, with the same
            // ordered probes and separate limits. The provider still encloses it.
            const auto start = now();
            const std::string fence = "\n) || exit 1\nprintf '\\036'\n(\n";
            auto rows =
                    run({"shell", "set -o pipefail\n(\n" + std::string(media::navigation_windows) +
                                          fence + std::string(media::navigation_displays) + fence +
                                          processes + "\n)"});
            auto first = rows.find('\036'), last = rows.rfind('\036');

            if (first == last || rows.find('\036', first + 1) != last) {
                throw VoyemuError("CAN_STALE", "ambiguous navigation probes");
            }

            windows = sample("windows", rows.substr(0, first), start);
            displays = sample("virtual_display", rows.substr(first + 1, last - first - 1), start);
            owners = sample("processes", rows.substr(last + 1), start);
        } else {
            auto single = [&](std::string name, std::string_view command) {
                const auto start = now();

                return sample(name, run({"shell", std::string(command)}), start);
            };
            windows = single("windows", media::navigation_windows);
            displays = single("virtual_display", media::navigation_displays);
            owners = single("processes", processes);
        }

        // The provider (including its SF observation) encloses all other probes.
        if (!suffix.empty()) {
            later = after();
        }

        const auto &snapshot = suffix.empty() ? history : later;

        return navigation_output(snapshot.at("presentation"), snapshot.at("link"),
                                 snapshot.value("navigation_local", ""),
                                 snapshot.value("navigation_layers", ""), windows, displays, owners,
                                 reason);
    };
    const auto before = probe("");
    const auto failure = reason;

    if (before) {
        read_frame();
    }

    const auto final = probe("_after");
    Json result{{"samples", std::move(samples)},
                {"clock", "host.steady"},
                {"attachment_verified", false},
                {"sdk_channel", nullptr},
                {"ivicast", nullptr},
                {"presentation_after", later.at("presentation")},
                {"link_after", later.at("link")},
                {"local_after", later.value("navigation_local", "")},
                {"layers_after", later.value("navigation_layers", "")}};

    if (before && before == final) {
        if (!navigation_continuity(history.at("presentation"), later.at("presentation"))) {
            result["failure"] = "revoked.journal";
        } else {
            result["candidate"] = navigation_candidate_json(*before);
        }
    } else {
        result["failure"] = !before ? failure : !final ? reason : "revoked.surface";
    }

    return result;
}

inline std::optional<NavigationOutput> navigation_pair(const Json &history) {
    const auto &e = history.at("navigation");
    std::map<std::string, std::string_view> samples;

    for (const auto &sample : e.at("samples")) {
        if (!samples.emplace(sample.at("probe").get<std::string>(),
                             sample.at("value").get_ref<const std::string &>())
                     .second) {
            return {};
        }
    }

    std::string reason;
    const auto before = navigation_output(
            history.at("presentation"), history.at("link"),
            history.at("navigation_local").get_ref<const std::string &>(),
            history.at("navigation_layers").get_ref<const std::string &>(), samples["windows"],
            samples["virtual_display"], samples["processes"], reason);

    if (!before || e.at("candidate") != navigation_candidate_json(*before)) {
        return {};
    }

    const auto after = navigation_output(e.at("presentation_after"), e.at("link_after"),
                                         e.at("local_after").get_ref<const std::string &>(),
                                         e.at("layers_after").get_ref<const std::string &>(),
                                         samples["windows_after"], samples["virtual_display_after"],
                                         samples["processes_after"], reason);

    if (before != after ||
        !navigation_continuity(history.at("presentation"), e.at("presentation_after"))) {
        return {};
    }

    return before;
}

inline std::optional<media::NavigationBinding>
navigation_binding(const Json &history, std::string_view instance,
                   media::NavigationBinding measured) try {
    const auto &k = measured.key;

    if (instance.empty() || history.at("source_instance") != instance ||
        history.at("session_id") != k.session || history.at("guest_boot_id") != k.android_boot ||
        history.at("android_generation") != k.android_generation ||
        history.at("cluster_generation") != k.qnx_generation ||
        history.at("cluster_alive") != true || !measured.nav || !measured.ivicast ||
        measured.producer_clock != "android.nanoTime" || measured.attachment.key != k ||
        history.at("navigation").at("attachment_verified") != true || !k.surface.identified() ||
        k.surface.channel != "Cluster-Navi-Display/ImageReader") {
        return {};
    }

    auto output = navigation_pair(history);

    if (!output) {
        return {};
    }

    output->surface.channel = k.surface.channel;
    const auto &x = output->exchange;

    if (output->surface != k.surface || output->subscriber_start != k.subscriber_start ||
        output->width != measured.geometry.width || output->height != measured.geometry.height ||
        x.ivc != k.ivc || x.show != k.show || x.seq != k.seq8 || x.view != k.view ||
        x.pid != k.subscriber_pid || x.uid != k.subscriber_uid ||
        x.registration != k.registration || x.observation != measured.attachment.observation ||
        x.event != measured.attachment.event ||
        (measured.producer_floor_ns && measured.producer_floor_ns != x.floor)) {
        return {};
    }

    const media::NavigationReceipt receipt{k, x.observation, x.publication, x.event, true};

    if (measured.receipt != media::NavigationReceipt{} && measured.receipt != receipt) {
        return {};
    }

    measured.producer_floor_ns = x.floor;
    measured.receipt = receipt;

    return measured;
} catch (const Json::exception &) {
    return {};
}

// Call on the Android producer, never on the graphics thread. A provider must
// revalidate both running guests, the CanBus incarnation and the Screen state.
template <class Channel, class Lease, class Observe>
bool pull_navigation(media::NavigationPull &pull, Channel &channel, const Lease &lease,
                     std::string_view instance, Observe current, int timeout_ms) {
    return pull.update(
            channel, lease,
            [&]() -> std::optional<media::NavigationBinding> {
                const auto state = current();

                if (!state) {
                    return {};
                }

                return navigation_binding(state->first, instance, state->second);
            },
            timeout_ms);
}
} // namespace voyemu

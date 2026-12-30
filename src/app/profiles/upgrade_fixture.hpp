#pragma once
#include "os/process.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace voyemu::upgrade_fixture {
inline void published_only(bool enabled) {
    if (!os::set_environment_variable("VOYEMU_UPGRADE_PUBLISHED_ONLY", enabled ? "1" : "")) {
        throw std::runtime_error("failed to select upgrade mode");
    }
}

// The static identity of a refused upgrade that a test attributes to its own code: a case label, a
// variant label and an optional count of verify_source callbacks. Labels and counts come from the
// test itself, so diagnostics name no machine, profile or session data.
struct RefusalCase {
    std::string_view label;
    std::string_view variant;
    const int *verify_source_calls{};
};

// One observed state of one tree entry: the time of the directory enumeration, one freshly queried
// by path and the digest of a file. The refusal compares the enumeration time and the digest,
// exactly as before; a disagreement of the two time observations is reported instead, so the
// judgement of a real change stays with the compared data.
struct EntryState {
    std::filesystem::file_time_type enumerated;
    std::filesystem::file_time_type queried;
    std::string digest;
    bool directory = false;

    bool same(const EntryState &other) const {
        return enumerated == other.enumerated && digest == other.digest;
    }
};

// The role of an entry in diagnostics: a closed set of roles, never a real name, token or digest.
inline std::string_view entry_role(const std::filesystem::path &path, bool directory) {
    const auto name = path.filename().string();
    const auto ends = [&](std::string_view suffix) {
        return name.size() >= suffix.size() && name.ends_with(suffix);
    };

    if (ends(".launch.lock")) {
        return "profile-launch-lock";
    }

    if (ends(".supervisor.lock")) {
        return "profile-supervisor-lock";
    }

    if (ends("configuration.lock")) {
        return "publication-configuration-lock";
    }

    return directory ? "directory" : "file";
}

// The difference of two snapshots in roles, kinds and intervals only: a refused upgrade reports
// what a machine changed without naming paths, writing digests or quoting contents.
inline std::string describe_refusal(const RefusalCase &probe, bool baseline_stable,
                                    const std::map<std::filesystem::path, EntryState> &before,
                                    const std::map<std::filesystem::path, EntryState> &after,
                                    const std::filesystem::path &launch) {
    std::vector<std::string> created, removed, changed;

    for (const auto &[path, state] : after) {
        const auto prior = before.find(path);

        if (prior == before.end()) {
            created.push_back(std::string(entry_role(path, state.directory)) + " observed=" +
                              (state.enumerated == state.queried ? "consistent" : "diverging"));
        } else if (!prior->second.same(state)) {
            const bool bytes = prior->second.digest != state.digest;
            const bool time = prior->second.enumerated != state.enumerated;
            std::string entry(entry_role(path, state.directory));

            entry += " kind=";

            if (bytes && time) {
                entry += "bytes-and-time";
            } else if (bytes) {
                entry += "bytes";
            } else {
                entry += "time";
            }

            entry += " time-ticks=" +
                     std::to_string(static_cast<long long>(
                             (state.enumerated - prior->second.enumerated).count()));
            entry += " queried-ticks=" + std::to_string(static_cast<long long>(
                                                 (state.queried - prior->second.queried).count()));
            entry += " observed=";

            if (state.enumerated != state.queried ||
                prior->second.enumerated != prior->second.queried) {
                entry += "diverging";
            } else {
                entry += "consistent";
            }

            changed.push_back(entry);
        }
    }

    for (const auto &[path, state] : before) {
        if (!after.contains(path)) {
            removed.push_back(std::string(entry_role(path, state.directory)));
        }
    }

    bool launch_lock = false, supervisor_lock = false;

    for (const auto &[path, state] : after) {
        const auto role = entry_role(path, state.directory);

        launch_lock = launch_lock || role == "profile-launch-lock";
        supervisor_lock = supervisor_lock || role == "profile-supervisor-lock";
    }

    std::string report = "; case=";

    report += probe.label.empty() ? std::string("unlabeled") : std::string(probe.label);

    if (!probe.variant.empty()) {
        report += "/" + std::string(probe.variant);
    }

    report += baseline_stable ? "; baseline=stable" : "; baseline=unstable";
    report += "; created=" + std::to_string(created.size());
    report += "; removed=" + std::to_string(removed.size());
    report += "; changed=" + std::to_string(changed.size());

    const auto summarize = [&](const char *what, const std::vector<std::string> &entries) {
        std::size_t shown = 0;
        std::string list;

        for (const auto &entry : entries) {
            if (shown++ == 4) {
                break;
            }

            list += " " + std::string(what) + "=" + entry;
        }

        if (entries.size() > shown) {
            list += " " + std::string(what) + "=more";
        }

        return list;
    };

    report += summarize("created", created);
    report += summarize("removed", removed);
    report += summarize("changed", changed);
    report += "; locks launch=";

    if (launch_lock) {
        report += "present";
    } else {
        report += "absent";
    }

    report += " supervisor=";

    if (supervisor_lock) {
        report += "present";
    } else {
        report += "absent";
    }

    std::error_code absent;
    const auto configuration = std::filesystem::exists(launch.parent_path() / "configuration.lock",
                                                       absent);

    report += " configuration=";

    if (configuration) {
        report += "present";
    } else {
        report += "absent";
    }

    if (probe.verify_source_calls != nullptr) {
        report += "; verify_source=" + std::to_string(*probe.verify_source_calls);
    }

    return report;
}

// Include directory timestamps to catch even a temporary publication followed by rollback.
inline void expect_refusal(const std::filesystem::path &seed, const std::filesystem::path &launch,
                           std::string_view operation, const std::function<void()> &upgrade,
                           const RefusalCase &probe = {}) {
    const auto snapshot = [&] {
        std::map<std::filesystem::path, EntryState> tree;

        for (const auto &base : {seed, launch}) {
            EntryState root{};

            root.directory = true;
            root.enumerated = std::filesystem::last_write_time(base);
            root.queried = root.enumerated;
            root.digest = "";
            tree[base] = root;

            for (const auto &entry : std::filesystem::recursive_directory_iterator(base)) {
                EntryState state{};

                state.directory = entry.is_directory();
                state.enumerated = entry.last_write_time();
                state.queried = std::filesystem::last_write_time(entry.path());
                state.digest = state.directory ? "" : sha256_file(entry.path());
                tree[entry.path()] = state;
            }
        }

        return tree;
    };
    const auto before = snapshot();
    // A second baseline separates a baseline that drifts between observations from an upgrade that
    // modifies the machine; it never replaces the strict comparison below.
    const auto recheck = snapshot();
    bool baseline_stable = true;

    for (const auto &[path, state] : before) {
        const auto again = recheck.find(path);

        if (again == recheck.end() || !again->second.same(state)) {
            baseline_stable = false;
        }
    }

    if (recheck.size() != before.size()) {
        baseline_stable = false;
    }

    published_only(true);

    try {
        upgrade();
    } catch (const VoyemuError &error) {
        published_only(false);
        const std::string_view message(error.what());

        if (!message.starts_with("ASSET_UNPUBLISHED:") ||
            message.find(operation) == std::string_view::npos) {
            throw;
        }

        const auto after = snapshot();

        for (const auto &[path, state] : before) {
            const auto later = after.find(path);

            if (later == after.end() || !later->second.same(state)) {
                throw std::runtime_error(
                        std::string(operation) + " refused after modifying the machine" +
                        describe_refusal(probe, baseline_stable, before, after, launch));
            }
        }

        if (after.size() != before.size()) {
            throw std::runtime_error(
                    std::string(operation) + " refused after modifying the machine" +
                    describe_refusal(probe, baseline_stable, before, after, launch));
        }

        return;
    }

    throw std::runtime_error(std::string(operation) + " accepted unpublished assets");
}
} // namespace voyemu::upgrade_fixture

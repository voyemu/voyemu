#pragma once
#include "os/process.hpp"
#include "pinned_asset.hpp"
#include "process.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace voyemu::upgrade_fixture {
inline void published_only(bool enabled) {
    if (!os::set_environment_variable("VOYEMU_UPGRADE_PUBLISHED_ONLY", enabled ? "1" : "")) {
        throw std::runtime_error("failed to select upgrade mode");
    }
}

// Only static labels and counts go into diagnostics. The profile selects exact lock paths.
struct RefusalCase {
    std::string_view label;
    std::string_view variant;
    const int *verify_source_calls{};
    std::string_view profile{};
};

// Use the publisher's resolved scope, not the (possibly empty) machine selector.
struct LockPaths {
    std::filesystem::path launch, supervisor, configuration;

    LockPaths(const std::filesystem::path &scoped, std::string_view profile)
        : configuration(scoped.parent_path() /
                        (scoped.filename().string() + ".configuration.lock")) {
        if (!profile.empty()) {
            launch = scoped / "active" / (std::string(profile) + ".launch.lock");
            supervisor = scoped / "active" / (std::string(profile) + ".supervisor.lock");
        }
    }

    std::string_view role(const std::filesystem::path &path, bool directory) const {
        if (path == launch) {
            return "profile-launch-lock";
        }

        if (path == supervisor) {
            return "profile-supervisor-lock";
        }

        if (path == configuration) {
            return "publication-configuration-lock";
        }

        return directory ? "directory" : "file";
    }
};

struct EntryState {
    // Roots and the sibling configuration lock are queried by path, never enumerated.
    std::optional<std::filesystem::file_time_type> enumerated;
    std::filesystem::file_time_type queried;
    std::string digest;
    bool directory = false;

    bool operator==(const EntryState &) const = default;

    bool unchanged_after(const EntryState &after) const {
        // NTFS directory enumeration can lag behind a direct query. Only accept it
        // catching up to the time already observed before the refused operation.
        return *this == after || (directory && after.directory && digest == after.digest &&
                                  queried == after.queried && enumerated && *enumerated < queried &&
                                  after.enumerated == queried);
    }

    std::string observation() const {
        if (!enumerated) {
            return "path-only";
        }

        return *enumerated == queried ? "consistent" : "diverging";
    }
};

using Snapshot = std::map<std::filesystem::path, EntryState>;

// Keep collection and comparison failures distinct from exceptions thrown by the operation.
struct SnapshotError final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct MachineChanged final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline Snapshot snapshot(const std::filesystem::path &seed, const std::filesystem::path &scoped,
                         const LockPaths &locks, std::string_view stage) {
    Snapshot tree;
    std::string_view role = "tree-root";
    const auto failure = [&](const std::string &code) {
        return SnapshotError("unreadable upgrade snapshot; stage=" + std::string(stage) +
                             "; role=" + std::string(role) + "; code=" + code);
    };

    try {
        for (const auto &base : {seed, scoped}) {
            role = "tree-root";
            tree[base] = {std::nullopt, std::filesystem::last_write_time(base), "", true};

            for (const auto &entry : std::filesystem::recursive_directory_iterator(base)) {
                role = locks.role(entry.path(), false);
                const bool directory = entry.is_directory();
                role = locks.role(entry.path(), directory);
                tree[entry.path()] = {entry.last_write_time(),
                                      std::filesystem::last_write_time(entry.path()),
                                      directory ? "" : sha256_file(entry.path()), directory};
                role = "directory";
            }
        }

        // This file is outside both trees. A failed query is not an absence.
        role = "publication-configuration-lock";
        const auto &path = locks.configuration;
        std::error_code code;
        const auto status = std::filesystem::symlink_status(path, code);

        if (code && code != std::errc::no_such_file_or_directory) {
            throw std::system_error(code);
        }

        if (status.type() != std::filesystem::file_type::not_found) {
            if (!std::filesystem::is_regular_file(status)) {
                throw std::system_error(std::make_error_code(std::errc::invalid_argument));
            }

            tree[path] = {std::nullopt, std::filesystem::last_write_time(path), sha256_file(path)};
        }
    } catch (const std::system_error &error) {
        throw failure(std::to_string(error.code().value()));
    } catch (const VoyemuError &error) {
        throw failure(std::string(error.code()));
    } catch (const std::exception &) {
        throw failure("read");
    }

    return tree;
}

// The difference of two snapshots in roles, kinds and intervals only: a refused upgrade reports
// what a machine changed without naming paths, writing digests or quoting contents.
inline std::string describe_refusal(const RefusalCase &probe, const Snapshot &before,
                                    const Snapshot &after, const LockPaths &locks) {
    std::vector<std::string> created, removed, changed;

    for (const auto &[path, state] : after) {
        const auto prior = before.find(path);

        if (prior == before.end()) {
            created.push_back(std::string(locks.role(path, state.directory)) +
                              " observed=" + state.observation());
        } else if (!prior->second.unchanged_after(state)) {
            const auto &old = prior->second;
            const bool bytes = old.digest != state.digest;
            const bool time = old.enumerated != state.enumerated || old.queried != state.queried;
            std::string entry(locks.role(path, state.directory));

            entry += " kind=";

            if (bytes && time) {
                entry += "bytes-and-time";
            } else if (bytes) {
                entry += "bytes";
            } else {
                entry += "time";
            }

            if (state.enumerated && old.enumerated) {
                entry += " time-ticks=" + std::to_string(static_cast<long long>(
                                                  (*state.enumerated - *old.enumerated).count()));
            }

            entry += " queried-ticks=" +
                     std::to_string(static_cast<long long>((state.queried - old.queried).count()));
            entry += " observed=" + old.observation() + "/" + state.observation();
            changed.push_back(entry);
        }
    }

    for (const auto &[path, state] : before) {
        if (!after.contains(path)) {
            removed.push_back(std::string(locks.role(path, state.directory)) +
                              " observed=" + state.observation());
        }
    }

    if (created.empty() && removed.empty() && changed.empty()) {
        return {};
    }

    std::string report = "; case=";

    report += probe.label.empty() ? std::string("unlabeled") : std::string(probe.label);

    if (!probe.variant.empty()) {
        report += "/" + std::string(probe.variant);
    }

    report += "; created=" + std::to_string(created.size());
    report += "; removed=" + std::to_string(removed.size());
    report += "; changed=" + std::to_string(changed.size());

    const auto summarize = [&](const char *what, const std::vector<std::string> &entries) {
        std::string list;
        std::size_t shown = 0;

        for (; shown < entries.size() && shown < 4; ++shown) {
            list += " " + std::string(what) + "=" + entries[shown];
        }

        if (entries.size() > shown) {
            list += " " + std::string(what) + "=more";
        }

        return list;
    };

    report += summarize("created", created);
    report += summarize("removed", removed);
    report += summarize("changed", changed);
    const auto presence = [&](const std::filesystem::path &path) {
        return std::string(before.contains(path) ? "present/" : "absent/") +
               (after.contains(path) ? "present" : "absent");
    };
    report += "; locks";

    if (!locks.launch.empty()) {
        report += " launch=" + presence(locks.launch) + " supervisor=" + presence(locks.supervisor);
    }

    report += " configuration=" + presence(locks.configuration);

    if (probe.verify_source_calls != nullptr) {
        report += "; verify_source=" + std::to_string(*probe.verify_source_calls);
    }

    return report;
}

// Include directory timestamps to catch even a temporary publication followed by rollback.
inline void expect_refusal(const std::filesystem::path &seed, const std::filesystem::path &launch,
                           std::string_view operation, const std::function<void()> &upgrade,
                           const RefusalCase &probe = {}) {
    const LockPaths locks(launch, probe.profile);
    const auto before = snapshot(seed, launch, locks, "before");

    published_only(true);

    try {
        upgrade();
    } catch (const VoyemuError &error) {
        published_only(false);
        const std::string_view message(error.what());

        if (error.code() != "ASSET_UNPUBLISHED" ||
            message.find(operation) == std::string_view::npos) {
            throw;
        }

        const auto after = snapshot(seed, launch, locks, "after");

        const auto changes = describe_refusal(probe, before, after, locks);

        if (!changes.empty()) {
            throw MachineChanged(std::string(operation) + " refused after modifying the machine" +
                                 changes);
        }

        return;
    } catch (...) {
        published_only(false);
        throw;
    }

    published_only(false);
    throw std::runtime_error(std::string(operation) + " accepted unpublished assets");
}
} // namespace voyemu::upgrade_fixture

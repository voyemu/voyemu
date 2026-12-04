#pragma once
#include "model.hpp"
namespace voyemu {
struct ProcessSpec;
namespace detail {
// Runs the owned vehicle helper and retains its bounded process output.
void run_vehicle_capture_helper(const ProcessSpec &command, const std::filesystem::path &stage);
} // namespace detail
// Whether the authoring directory of a profile declares a cluster: its profile-qnx.json names the
// hardware adapter that builds it or the owner update that holds its images, or it is not marked
// incomplete. A vehicle capture of a profile without a cluster writes an incomplete draft
// profile-qnx.json with only the captured pins; the profile keeps building without the cluster
// until the adapter is contributed. Anything but a
// regular file stays declared, so the checks of the cluster reject it.
bool profile_declares_cluster(const std::filesystem::path &directory);
// Whether fetch --source=adb captures the inputs that capture.json lists instead of pulling the
// pinned originals: the profile is incomplete, or capture.json declares a qnx section for a profile
// that declares no cluster yet.
bool vehicle_capture_selected(const std::filesystem::path &directory);
// Materializes only missing profile-pinned IMG files from a local owner update.zip.
Json materialize_qnx_originals(const std::filesystem::path &root, std::string_view profile,
                               bool offline = false, std::uint64_t reserve_bytes = 20ULL << 30);
// Explicit physical serial; captures draft owner inputs and SHA without changing the vehicle.
Json capture_vehicle_inputs(const std::filesystem::path &root, std::string_view profile,
                            const std::string &serial, bool offline = false);
// Whether the capture.json of a profile declares a read-only cluster survey. A ready profile keeps
// its pinned originals and ordinary adb import; the survey is recorded beside them and never
// rewrites profile.json.
bool profile_declares_survey(const std::filesystem::path &directory);
// Explicit physical serial; records the read-only cluster survey of a published profile beside its
// imported originals without contacting the vehicle for a write and without touching profile.json.
Json survey_vehicle_inputs(const std::filesystem::path &root, std::string_view profile,
                           const std::string &serial, bool offline = false);
} // namespace voyemu

#pragma once
#include "cli_messages.hpp"
#include "core/process.hpp"
#include "os/fs.hpp"
#include <filesystem>
#include <string>
#include <string_view>

namespace voyemu::cli {
// The one explicit input of build and export.
//
// build takes an owner update archive, a fetch kit or fetch library directory, or a vehicle.
// export takes an owner update archive or a vehicle; a kit is not an export source, because an
// exported kit starts from the original inputs, never from another kit.
struct SourceSelection {
    enum class Kind {
        // A local owner update archive verified by pins.
        UpdateArchive,
        // A fetch kit directory of this profile, or a fetch library root holding it.
        FetchKit,
        // A physical vehicle over adb: --source=adb, --source=SERIAL, --source=IP:PORT.
        Device,
    };
    Kind kind = Kind::UpdateArchive;
    // The resolved local path of UpdateArchive and FetchKit; empty for Device.
    std::filesystem::path path;
    // The adb serial of Device; --source=adb leaves it empty and resolves the single device.
    std::string device;
    // IP:PORT network adb text.
    bool network = false;
};

// Whether the text is exactly an IPv4 address and TCP port for network adb.
bool network_device_text(std::string_view value);

// Whether the text can name an adb serial without being a path.
bool device_serial_text(std::string_view value);

// Classifies the --source value of build (allow_kit) or export (no kit).
//
// adb is the auto device selector; an IPv4:port is network adb; a text with a path shape, or one
// that names an existing file or directory, is a local source; a bare word that matches no local
// file is a serial. A wrong local path fails as a local source and never connects to adb.
SourceSelection select_command_source(std::string_view value, bool allow_kit);

// The payload/originals directory of the kit that source selects for profile: the directory of
// --source=<kit> itself, or <source>/<profile> when the source names the fetch library root.
// Everything is read in place; nothing is copied.
std::filesystem::path resolve_fetch_kit(const std::filesystem::path &source,
                                        std::string_view profile);

// One authorized device for build and export.
//
// An empty requested value resolves the only connected device: none and several both stop with a
// clear error, several naming one --source command per device. A serial must be one exact entry
// of `adb devices` in the device state, and IP:PORT connects first. The adb path of a repeatable
// unit test is a fake script; production passes the adb that deps installed.
std::string resolve_command_device(const std::filesystem::path &adb,
                                   const std::filesystem::path &work,
                                   std::string_view requested = {});
} // namespace voyemu::cli

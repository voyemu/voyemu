#include "source_selection.hpp"
#include "cli_arguments.hpp"
#include "core/progress.hpp"
#include "error.hpp"
#include <cctype>
#include <regex>
#include <sstream>

namespace voyemu::cli {
namespace {
std::string trim(const std::string &text) {
    auto value = text;

    while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' ||
                              value.back() == '\t')) {
        value.pop_back();
    }

    return value;
}

// The states of `adb devices` that authorize build and export; everything else, from unauthorized
// to offline, is read as absent, so the messages name only usable vehicles.
bool device_ready(const std::string &state) {
    return state == "device";
}

// The parsed `adb devices` lines of this adb, or SOURCE_ADB when it cannot run.
std::vector<std::pair<std::string, std::string>> adb_devices(const std::filesystem::path &adb,
                                                             const std::filesystem::path &work) {
    ProcessSpec command;

    command.executable = adb;
    command.arguments = {"devices"};
    command.directory = work;
    command.output = work / "adb-devices.log";
    const auto result = execute(command, 30000, 64 * 1024);

    if (result.exit_code || result.timed_out) {
        throw LocalizedError("SOURCE_ADB", "error.adb_unavailable");
    }

    std::vector<std::pair<std::string, std::string>> devices;
    std::string line;
    std::istringstream lines(result.output);

    while (std::getline(lines, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }

        const auto separator = line.find('\t');

        if (separator == std::string::npos) {
            continue;
        }

        auto serial = line.substr(0, separator), state = line.substr(separator + 1);

        if (serial.empty() || serial.find_first_of(" \t") != std::string::npos ||
            state.find_first_of(" \t") != std::string::npos) {
            throw LocalizedError("SOURCE_ADB", "error.adb_unavailable");
        }

        devices.emplace_back(std::move(serial), std::move(state));
    }

    return devices;
}

// One example line per connected device: how to select exactly it.
std::string device_examples(const std::vector<std::pair<std::string, std::string>> &ready) {
    std::string list;

    for (const auto &device : ready) {
        list += "\n  " + device.first + " -> voyemu build PROFILE --source=" + device.first;
    }

    return list;
}
} // namespace

bool network_device_text(std::string_view value) {
    static const std::regex pattern(R"(^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3}):(\d{1,5})$)");
    const std::string text(value);
    std::smatch match;

    if (!std::regex_match(text, match, pattern)) {
        return false;
    }

    for (const auto part : {1, 2, 3, 4}) {
        const std::string number = match[part].str();

        if (number.size() > 3 || std::stoi(number) > 255) {
            return false;
        }
    }

    return !match[5].str().empty() && std::stoi(match[5].str()) > 0 &&
           std::stoi(match[5].str()) <= 65535;
}

bool device_serial_text(std::string_view value) {
    static const std::regex pattern(R"(^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$)");
    const std::string text(value);

    if (!std::regex_match(text, pattern)) {
        return false;
    }

    for (const auto c : value) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == ':' ||
            c == '-') {
            continue;
        }

        return false;
    }

    return true;
}

SourceSelection select_command_source(std::string_view text, bool allow_kit) {
    const std::string value(text);

    if (value == "adb") {
        return {SourceSelection::Kind::Device, {}, {}, false};
    }

    // A text of the IP:PORT shape never becomes a serial: it names an address, and an
    // invalid one stops before adb with a clear error.
    static const std::regex dotted(R"(^\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}:\d{1,6}$)");
    const std::string address(value);

    if (!network_device_text(value) && std::regex_match(address, dotted)) {
        throw LocalizedError("SOURCE_ARGUMENT", "error.source_value",
                             {{"value", progress::path_text(value)}});
    }

    if (network_device_text(value)) {
        SourceSelection selection;
        selection.kind = SourceSelection::Kind::Device;
        selection.device = value;
        selection.network = true;

        return selection;
    }

    // Bare update archive names stay local even when absent, never reaching adb as serials.
    const auto archive_word = [](const std::string &word) {
        if (word.size() <= 4) {
            return false;
        }

        auto suffix = word.substr(word.size() - 4);

        for (auto &c : suffix) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        return suffix == ".zip" || suffix == ".tgz";
    };

    constexpr char native_separator = std::filesystem::path::preferred_separator;
    const bool path_shape = value.find('/') != std::string::npos ||
                            value.find(native_separator) != std::string::npos ||
                            value.starts_with('~') || value == "." ||
                            (!value.empty() && archive_word(value));

    // A bare word that names no local source is a serial; an existing file or directory is
    // always local, so a wrong path never connects to adb.
    std::filesystem::path candidate;

    if (path_shape) {
        candidate = user_path(value, true);
    } else {
        const auto absolute = std::filesystem::absolute(path_from_utf8(value));

        if (std::filesystem::exists(absolute) || std::filesystem::is_symlink(absolute)) {
            candidate = user_path(value, true);
        } else if (device_serial_text(value)) {
            SourceSelection selection;
            selection.kind = SourceSelection::Kind::Device;
            selection.device = value;

            return selection;
        } else {
            throw LocalizedError("SOURCE_ARGUMENT", "error.source_value",
                                 {{"value", progress::path_text(value)}});
        }
    }

    if (std::filesystem::is_regular_file(candidate)) {
        SourceSelection selection;
        selection.kind = SourceSelection::Kind::UpdateArchive;
        selection.path = candidate;

        return selection;
    }

    if (std::filesystem::is_directory(candidate)) {
        if (!allow_kit) {
            throw LocalizedError("EXPORT_SOURCE", "error.export_source",
                                 {{"path", progress::path_text(candidate)}});
        }

        SourceSelection selection;
        selection.kind = SourceSelection::Kind::FetchKit;
        selection.path = candidate;

        return selection;
    }

    throw LocalizedError("SOURCE_PATH", "error.source_path",
                         {{"path", progress::path_text(candidate)}});
}

std::filesystem::path resolve_fetch_kit(const std::filesystem::path &source,
                                        std::string_view profile) {
    std::filesystem::path kit = source;

    if (!std::filesystem::is_regular_file(kit / "fetch.json")) {
        const auto library = kit / std::string(profile);

        if (std::filesystem::is_regular_file(library / "fetch.json")) {
            kit = library;
        } else {
            throw LocalizedError(
                    "SOURCE_KIT", "error.source_kit",
                    {{"source", progress::path_text(source)}, {"profile", std::string(profile)}});
        }
    }

    // Links of the user path resolve, so the kit stays one ordinary verified directory.
    kit = std::filesystem::weakly_canonical(kit);
    const auto originals = kit / "payload" / "originals";

    if (!std::filesystem::is_directory(originals)) {
        throw LocalizedError("SOURCE_KIT", "error.source_kit_payload",
                             {{"source", progress::path_text(source)}});
    }

    return originals;
}

std::string resolve_command_device(const std::filesystem::path &adb,
                                   const std::filesystem::path &work, std::string_view requested) {
    const std::string address(requested);

    if (network_device_text(address)) {
        ProcessSpec connect;
        connect.executable = adb;
        connect.arguments = {"connect", address};
        connect.directory = work;
        connect.output = work / "adb-connect.log";
        const auto result = execute(connect, 30000, 16 * 1024);
        const auto answer = trim(result.output);

        if (result.exit_code || result.timed_out ||
            (answer.find("connected to") == std::string::npos &&
             answer.find("already connected to") == std::string::npos)) {
            throw LocalizedError("SOURCE_ADB", "error.adb_connect",
                                 {{"device", address}, {"output", answer}});
        }
    }

    const auto devices = adb_devices(adb, work);
    std::vector<std::pair<std::string, std::string>> ready;

    for (const auto &device : devices) {
        if (device_ready(device.second)) {
            ready.push_back(device);
        }
    }

    if (!address.empty()) {
        for (const auto &device : ready) {
            if (device.first == address) {
                return address;
            }
        }

        throw LocalizedError("SOURCE_ADB", "error.adb_unknown_device",
                             {{"device", address}, {"devices", device_examples(ready)}});
    }

    if (ready.empty()) {
        throw LocalizedError("SOURCE_ADB", "error.adb_none");
    }

    if (ready.size() > 1) {
        throw LocalizedError("SOURCE_ADB", "error.adb_multiple",
                             {{"devices", device_examples(ready)}});
    }

    return ready.front().first;
}
} // namespace voyemu::cli

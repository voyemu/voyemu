#include "init_service.hpp"
#include "error.hpp"
#include <vector>
namespace voyemu {
namespace {
std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> result;
    std::size_t at = 0;

    while (at < line.size()) {
        const auto start = line.find_first_not_of(" \t", at);

        if (start == std::string_view::npos) {
            break;
        }

        const auto end = line.find_first_of(" \t", start);
        result.push_back(line.substr(start, end == std::string_view::npos ? end : end - start));
        at = end == std::string_view::npos ? line.size() : end;
    }

    return result;
}

void check_input(std::string_view text, std::string_view name) {
    if (name.empty() || name.size() > 64 ||
        name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
                std::string_view::npos) {
        throw VoyemuError("INIT_SERVICE", "valid service name required");
    }

    if (text.size() > (1U << 20) || text.find('\r') != std::string_view::npos) {
        throw VoyemuError("INIT_SERVICE", "bounded LF init text required");
    }
}
} // namespace

std::string remove_init_service(std::string_view text, std::string_view name) {
    if (name.empty() || name.size() > 64 ||
        name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
                std::string_view::npos) {
        throw VoyemuError("INIT_SERVICE", "valid service name required");
    }

    if (text.size() > (1U << 20) || text.find('\r') != std::string_view::npos) {
        throw VoyemuError("INIT_SERVICE", "bounded LF init text required");
    }

    std::string result, held;
    unsigned services = 0, starts = 0;
    bool removing = false;

    for (std::size_t at = 0; at < text.size();) {
        const auto end = text.find('\n', at);
        const auto next = end == std::string_view::npos ? text.size() : end + 1;
        const auto line = text.substr(at, next - at);
        const auto content = text.substr(at,
                                         (end == std::string_view::npos ? text.size() : end) - at);
        const auto tokens = words(content);
        at = next;

        // Like init, a service section runs to the next section keyword, whatever the indentation.
        // Blank and comment lines are held until it is known whether an option follows them (they
        // go) or the next section (they stay).
        if (removing) {
            if (tokens.empty() || tokens.front().front() == '#') {
                held += line;
                continue;
            }

            if (tokens.front() != "on" && tokens.front() != "service" &&
                tokens.front() != "import") {
                held.clear();
                continue;
            }

            removing = false;
            result += held;
            held.clear();
        }

        if (tokens.size() >= 3 && tokens[0] == "service" && tokens[1] == name) {
            ++services;
            removing = true;
            continue;
        }

        if (tokens.size() == 2 && tokens[0] == "start" && tokens[1] == name) {
            ++starts;
            continue;
        }

        result += line;
    }

    result += held;

    if (services != 1 || starts == 0) {
        throw VoyemuError("INIT_SERVICE", "init text must declare service " + std::string(name) +
                                                  " once and start it");
    }

    return result;
}

std::string carry_init_service(std::string_view text, std::string_view name) {
    check_input(text, name);
    std::string result, action, service;
    unsigned services = 0, starts = 0;
    // The section of the current line: none before the first section keyword, an action, the
    // service name or another service.
    enum class Section {
        none,
        action,
        named,
        other
    } section = Section::none;

    for (std::size_t at = 0; at < text.size();) {
        const auto end = text.find('\n', at);
        const auto next = end == std::string_view::npos ? text.size() : end + 1;
        const auto content = text.substr(at,
                                         (end == std::string_view::npos ? text.size() : end) - at);
        const auto tokens = words(content);
        at = next;

        if (tokens.empty() || tokens.front().front() == '#') {
            continue;
        }

        if (tokens[0] == "on" || tokens[0] == "service" || tokens[0] == "import") {
            const bool named = tokens.size() >= 3 && tokens[0] == "service" && tokens[1] == name;
            section = tokens[0] == "on" ? Section::action : named ? Section::named : Section::other;
            action = section == Section::action ? std::string(content) + "\n" : std::string{};

            if (named) {
                ++services;
                service = std::string(content) + "\n";
            }

            continue;
        }

        if (section == Section::named) {
            service += std::string(content) + "\n";
        } else if (section == Section::action && tokens.size() == 2 && tokens[0] == "start" &&
                   tokens[1] == name) {
            ++starts;
            result += action + std::string(content) + "\n\n";
        }
    }

    if (services != 1 || starts == 0) {
        throw VoyemuError("INIT_SERVICE", "init text must declare service " + std::string(name) +
                                                  " once and start it");
    }

    return result + service;
}
} // namespace voyemu

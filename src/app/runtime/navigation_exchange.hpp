#pragma once
#include "model.hpp"
#include "navigation_source.hpp"
#include <set>

namespace voyemu {
// A complete ring suffix, not the last occurrence of a successful submission.
struct NavigationExchange {
    std::uint64_t ivc{}, show{}, registration{}, observation{}, event{}, publication{}, floor{};
    unsigned seq{}, pid{}, uid{}, task{};
    media::NavigationView view{};
    std::int64_t submission{};
    bool operator==(const NavigationExchange &) const = default;
};

inline bool navigation_number(std::string_view line, std::string_view prefix, auto &value) {
    const auto at = line.find(prefix);

    if (at == line.npos || line.find(prefix, at + prefix.size()) != line.npos) {
        return false;
    }

    line.remove_prefix(at + prefix.size());
    line = line.substr(0, line.find(' '));
    const auto last = line.data() + line.size();
    // from_chars parses [first, last) and needs no null terminator behind the passed range.
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
    const auto parsed = std::from_chars(line.data(), last, value);

    return parsed.ec == std::errc{} && parsed.ptr == last;
}

inline bool navigation_record(std::string_view &line, std::int64_t &event, std::int64_t &time) {
    auto field = [&](std::string_view prefix, std::int64_t &value) {
        if (!line.starts_with(prefix)) {
            return false;
        }

        line.remove_prefix(prefix.size());

        if (line.empty() || line.front() == '0') {
            return false;
        }

        const auto end = line.data() + line.size();
        // from_chars parses [first, last) and needs no null terminator behind the passed range.
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
        const auto parsed = std::from_chars(line.data(), end, value);

        if (parsed.ec != std::errc{} || value <= 0 || parsed.ptr == end || *parsed.ptr != ' ') {
            return false;
        }

        line.remove_prefix(parsed.ptr - line.data() + 1);

        return true;
    };
    std::int64_t next{}, stamp{};

    if (!field("event=", next) || !field("mono_ns=", stamp) || line.empty() ||
        (event && next - 1 != event) || stamp <= time) {
        return false;
    }

    event = next;
    time = stamp;

    return true;
}

// Shared by the pre-read fence and admission/revalidation. The local presenter
// is a live Binder snapshot, independent of the 64-entry diagnostic ring.
inline std::optional<NavigationExchange>
navigation_exchange(const Json &events, const Json &link, std::string_view local,
                    const media::NavigationSurface &surface) try {
    NavigationExchange x;

    if (!events.is_array() || events.size() > 64 || link.at("state") != "connected" ||
        !navigation_number(local, " task=", x.task) || !x.task ||
        surface.window.find(" task=" + std::to_string(x.task) + " ") == surface.window.npos ||
        !navigation_number(local, " ivc=", x.ivc) || !x.ivc || link.at("generation") != x.ivc ||
        !navigation_number(local, " show=", x.show) || !x.show ||
        !navigation_number(local, " seq8=", x.seq) || x.seq > 255 ||
        !navigation_number(local, " sub=", x.registration) || !x.registration ||
        !navigation_number(local, " pid=", x.pid) || !x.pid || x.pid == surface.owner_pid ||
        !navigation_number(local, " uid=", x.uid) || !x.uid) {
        return {};
    }

    x.view = local.find(" category=qg.car.cluster.NAVI_SMALL ") != local.npos
                     ? media::NavigationView::small
                     : media::NavigationView::full;
    const auto category = x.view == media::NavigationView::small ? "qg.car.cluster.NAVI_SMALL"
                                                                 : "qg.car.cluster.NAVI_FULL";
    const auto sub = " sub=" + std::to_string(x.registration) + " pid=" + std::to_string(x.pid) +
                     " uid=" + std::to_string(x.uid);
    const auto sequence = " seq8=" + std::to_string(x.seq) + " category=" + category;
    const auto ivc = " ivc=" + std::to_string(x.ivc);
    const auto identity = ivc + " show=" + std::to_string(x.show) + sequence + sub;

    if (local != "local task=" + std::to_string(x.task) + identity) {
        return {};
    }

    std::int64_t serial{}, stamp{};
    struct Entry {
        std::string_view text;
        std::uint64_t time;
        std::int64_t serial;
    };
    std::vector<Entry> records;
    bool registration = false;

    for (const auto &entry : events) {
        std::string_view line = entry.get_ref<const std::string &>();

        if (!navigation_record(line, serial, stamp)) {
            return {};
        }

        if (line.starts_with("register local")) {
            if (registration || line != "register local" + sub) {
                return {};
            }

            registration = true;
        }

        if (line.starts_with("0x80 ")) {
            records.clear();
        }

        records.push_back({line, static_cast<std::uint64_t>(stamp), serial});
    }

    if (records.size() < 8 || records[1].text != "open" + identity) {
        return {};
    }

    const auto queued = std::string("callback queued=true category=") + category + " switch=1";
    const auto ready = "txn3 pid=" + std::to_string(surface.owner_pid) + " state=1";
    std::set<std::uint64_t> ids{x.registration};
    bool owner = false, nav = false;
    std::size_t i = 2;
    // The owner may report NAVI while Binder is still delivering callbacks.
    auto state = [&] {
        while (i < records.size() && records[i].text == ready && owner) {
            nav = true;
            ++i;
        }
    };

    while (i < records.size() && records[i].text != queued + sub) {
        const auto observer = records[i++].text;
        std::uint64_t id{};
        unsigned pid{}, uid{};

        if (!navigation_number(observer, " sub=", id) || !id || !ids.insert(id).second ||
            !navigation_number(observer, " pid=", pid) || !pid || pid == x.pid ||
            !navigation_number(observer, " uid=", uid) || !uid ||
            observer != queued + " sub=" + std::to_string(id) + " pid=" + std::to_string(pid) +
                                " uid=" + std::to_string(uid)) {
            return {};
        }

        if (pid == surface.owner_pid) {
            if (owner || uid != surface.owner_uid) {
                return {};
            }

            owner = true;
        }

        state();
    }

    if (!owner || i == records.size() ||
        records[0].text !=
                "0x80" + ivc + sequence + " switch=1 subscribers=" + std::to_string(ids.size())) {
        return {};
    }

    const auto callback_time = records[i++].time;
    state();

    if (i == records.size()) {
        return {};
    }

    const auto txn = records[i++];
    state();

    if (i == records.size()) {
        return {};
    }

    const auto attachment = records[i++].text;
    state();

    if (i == records.size()) {
        return {};
    }

    x.submission = records[i].serial;
    const auto sent = records[i++].text;
    state();

    if (!nav || i != records.size() ||
        !navigation_number(txn.text, " observation=", x.observation) || !x.observation ||
        !navigation_number(attachment, " surfaceEvent=", x.event) || !x.event ||
        !navigation_number(attachment, " floor_ns=", x.floor) || x.floor <= callback_time ||
        x.floor >= txn.time || !navigation_number(sent, " publication=", x.publication) ||
        !x.publication) {
        return {};
    }

    const auto obs = " observation=" + std::to_string(x.observation);
    const auto event = " surfaceEvent=" + std::to_string(x.event);

    if (txn.text != "txn5" + obs + " ambiguous=true" + identity ||
        attachment != "attachment" + obs + " display=" + std::to_string(surface.logical_display) +
                              event + " floor_ns=" + std::to_string(x.floor) + identity ||
        sent != "0x60 submitted=true publication=" + std::to_string(x.publication) + obs + event +
                        identity) {
        return {};
    }

    return x;
} catch (const Json::exception &) {
    return {};
}
} // namespace voyemu

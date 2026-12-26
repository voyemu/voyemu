#include "orphan_scope_posix.hpp"
#include <iostream>

using namespace voyemu;
using namespace voyemu::session_detail;

int main() try {
    const std::string token(32, 'a'), id(32, 'b'), hash(64, 'c');
    const auto selected = machine_identity("sample", "sample");
    const auto implicit = machine_identity("sample", "");
    const std::filesystem::path seed = "/one/sample";
    OrphanScope expected;

    expected.active = {{"schema", 1}, {"profile", "sample"}, {"session_id", id}};
    expected.automation = expected.active;
    expected.automation["ownership_id"] = token;
    expected.selection = {
            {"machine", "sample"}, {"seed", seed.string()}, {"manifest_sha256", hash}};
    expected.activation = expected.selection;
    expected.activation.update({{"profile", "sample"}, {"schema", 1}});
    expected.files = Json::array({1, 2});
    expected.supervisor = {
            {"creator_pid", 11},
            {"qnx_pid", 12},
            {"android_processes", {{"phase", "recorded"}, {"sdk_pid", 33}, {"frontend_pid", 14}}}};
    expected.hosts = Json::array({{{"pid", 22}}, {{"pid", 23}}});
    expected.runtime = {{"android_pid", 33},
                        {"qnx_pid", 15},
                        {"deliveries", {{"qnx", {{"pid", 16}}}, {"frontend", {{"pid", 17}}}}}};
    int refused = 0, entries = 0;
    auto execute = [&] {
        ++entries;
    };
    auto reject = [&](auto attempt) {
        try {
            attempt();
        } catch (const VoyemuError &) {
            if (entries == 0) {
                ++refused;

                return;
            }
        }

        throw std::runtime_error("recovery was not rejected before execution");
    };
    auto run = [&](const OrphanScope &current, auto machine, auto path, auto ownership) {
        with_orphan_scope(
                current,
                [&] {
                    verify_orphan_scope(current, machine, path, hash, ownership);

                    return current;
                },
                execute);
    };
    reject([&] {
        run(expected, selected, "/two/sample", token);
    });
    reject([&] {
        run(expected, implicit, seed, token);
    });
    reject([&] {
        run(expected, selected, seed, id);
    });
    auto original = expected;
    original.selection = nullptr;
    original.activation["machine"] = "";
    reject([&] {
        run(original, selected, seed, token);
    });

    for (const auto member :
         {&OrphanScope::active, &OrphanScope::automation, &OrphanScope::selection,
          &OrphanScope::activation, &OrphanScope::files, &OrphanScope::supervisor,
          &OrphanScope::hosts, &OrphanScope::runtime}) {
        auto replaced = expected;
        replaced.*member = nullptr;
        reject([&] {
            with_orphan_scope(
                    expected,
                    [&] {
                        return replaced;
                    },
                    execute);
        });
    }

    reject([&] {
        with_orphan_scope(
                expected,
                []() -> OrphanScope {
                    throw VoyemuError("SESSION_OWNER", "unreadable");
                },
                execute);
    });
    auto probe = [&](int target, ProcessPresence state) {
        with_absent_processes(
                expected.supervisor, expected.runtime, expected.hosts,
                [&](pid_t pid) {
                    return pid == target ? state : ProcessPresence::absent;
                },
                execute);
    };

    for (int pid : {11, 12, 14, 15, 16, 17, 22, 23, 33}) {
        for (const auto state : {ProcessPresence::unknown, ProcessPresence::present}) {
            reject([&] {
                probe(pid, state);
            });
        }
    }

    for (Json value : {Json(-1), Json(0), Json(1), Json(1ULL << 40), Json(2.5), Json("22")}) {
        expected.hosts[0]["pid"] = value;
        reject([&] {
            probe(0, ProcessPresence::absent);
        });
    }

    expected.hosts[0]["pid"] = 22;
    auto &sdk = expected.supervisor["android_processes"];
    sdk["sdk_pid_namespace"] = "other";
    reject([&] {
        probe(0, ProcessPresence::absent);
    });
    sdk["sdk_pid_namespace"] = "posix";
    sdk["sdk_identity"] = {{"pid", 66}, {"start", "other"}};
    reject([&] {
        probe(0, ProcessPresence::absent);
    });
    sdk.erase("sdk_identity");
    auto replacement = expected;
    replacement.activation["seed"] = replacement.selection["seed"] = "/two/sample";
    reject([&] {
        run(replacement, selected, seed, token);
    });
    replacement = expected;
    replacement.active["profile"] = "different";
    reject([&] {
        run(replacement, selected, seed, token);
    });
    replacement = expected;
    replacement.files[1] = 3;
    reject([&] {
        with_orphan_scope(
                expected,
                [&] {
                    return replacement;
                },
                execute);
    });
    // Regression: a stopped exclusive epoch fenced by a fresh start must not adopt the new
    // caller's ownership id. An unbound fence succeeds; a bound caller with a different id is
    // refused, and the same old id is accepted.
    const std::string fresh(32, 'd');
    auto refuse = [&](auto attempt) {
        const auto before = entries;

        try {
            attempt();
        } catch (const VoyemuError &) {
            return before == entries;
        }

        return false;
    };
    const auto check_refused = [&](bool verdict) {
        if (!verdict) {
            throw std::runtime_error("ownership fence regression");
        }
    };
    check_refused(refuse([&] {
        run(expected, selected, seed, fresh);
    }));
    run(expected, selected, seed, token);
    run(expected, selected, seed, "");

    // Regression: a stopped public epoch (no automation record) fences a fresh start, but an
    // ownership-bound stop or refresh cannot target it.
    replacement = expected;
    replacement.automation = nullptr;
    run(replacement, selected, seed, "");
    check_refused(refuse([&] {
        run(replacement, selected, seed, fresh);
    }));

    // Regression: a malformed automation record is a refusal for every caller, never an
    // exception — also for a bound explicit stop.
    for (const Json broken : {Json("owner"), Json(1), Json(Json::array({token}))}) {
        replacement = expected;
        replacement.automation = broken;
        check_refused(refuse([&] {
            run(replacement, selected, seed, "");
        }));
        check_refused(refuse([&] {
            run(replacement, selected, seed, fresh);
        }));
        check_refused(refuse([&] {
            run(replacement, selected, seed, token);
        }));
    }

    // Regression: a missing automation member of an otherwise object record refuses a bound
    // stop instead of throwing.
    replacement = expected;
    replacement.automation.erase("ownership_id");
    check_refused(refuse([&] {
        run(replacement, selected, seed, fresh);
    }));
    check_refused(refuse([&] {
        run(replacement, selected, seed, token);
    }));
    std::cout << "ownership fence regression refusals passed\n";
    std::cout << "refusals=" << refused << " executor_entries=" << entries << '\n';
    run(expected, selected, seed, token);
    run(original, implicit, seed, token);
    probe(0, ProcessPresence::absent);
    std::cout << "positive_entries=" << entries << '\n';

    return entries == 6 ? 0 : 1;
} catch (const std::exception &error) {
    // A refusal signal leaves main as an honest failure message, not an uncaught exception.
    std::cerr << error.what() << '\n';

    return 1;
}

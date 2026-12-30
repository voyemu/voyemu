#include "api.hpp"
#include "guest_android_fake.hpp"
#include "profile_catalog.hpp"
#include "session.hpp"
#include <cassert>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
using namespace voyemu;

// Usage: ui_tree_test <scratch directory> [attached observer surfaces]
int main(int argc, char **argv) try {
    assert(argc == 2 || argc == 3);
    const auto root = std::filesystem::path(argv[1]) / ("voyemu-ui-tree-" + random_token());
    const auto id = random_token();
    const std::string profile =
            embedded_profile_names(ProfilePlatform::qinggan09, ProfileBoard::sa8155).at(0);
    const auto auth = random_token();
    const auto directory = root / ".local/machines" / profile / "sessions" / id;

    ensure_private_directory(directory);
    // Held by pointer so the terminal record is written before the scratch root is removed.
    auto session = std::make_unique<Session>(directory, id);
    write_private_json(root / ".local/machines" / profile / "active" / (profile + ".json"),
                       {{"schema", 1},
                        {"session_id", id},
                        {"directory", directory.string()},
                        {"endpoint", "owned-tree-fixture"}});
    const std::string boot = "aaaaaaaa-1111-2222-3333-444444444444",
                      other_boot = "bbbbbbbb-1111-2222-3333-444444444444";
    unsigned controls = 0, dispatches = 0;
    bool changed_pid = false, changed_boot = false;
    std::string rejection;
    // The number of reads that the guest still rejects with the reason of rejection.
    unsigned rejected_reads = ~0u;
    unsigned ui_reads = 0;
    Json last_ui;
    Json node = {{"id", "1"},
                 {"parent", nullptr},
                 {"window_id", 8},
                 {"resource_id", "example:id/switch"},
                 {"class", "android.widget.Switch"},
                 {"text", "Light"},
                 {"description", ""},
                 {"bounds", {10, 20, 50, 60}},
                 {"clipped_bounds", {10, 20, 50, 60}},
                 {"visible", true},
                 {"enabled", true},
                 {"clickable", true},
                 {"actionable", true},
                 {"checked", false},
                 {"text_redacted", false}};
    Json primary = {{"surface", "media_primary"},
                    {"display_id", 0},
                    {"status", "ok"},
                    {"complete", true},
                    {"windows", Json::array({{{"id", 8}, {"package", "example"}}})},
                    {"nodes", Json::array({node})}};
    Json secondary = {{"surface", "media_secondary"},
                      {"display_id", 1},
                      {"status", "unsupported"},
                      {"reason", "api28_secondary_tree_not_verified"}};
    Json rear_node = node;
    rear_node["screen"] = "rear";
    Json rear = {{"surface", "media_rear"},
                 {"display_id", 5},
                 {"status", "ok"},
                 {"complete", true},
                 {"windows", Json::array({{{"id", 9}, {"package", "example"}}})},
                 {"nodes", Json::array({rear_node})}};
    api::Transports transports;
    auto guest = std::make_shared<api::ScriptedGuestAndroid>();
    transports.android = guest;
    guest->owner = [&](const Json &, bool, int) {
        ++controls;

        return Json{
                {"ok", true},
                {"session_id", id},
                {"android_pid", 123},
                {"connection",
                 {{"port", 23456u},
                  {"auth", auth},
                  {"boot_id", boot},
                  {"observer_pid", 777},
                  {"api_level",
                   primary.value("source", Json()) == "api30_viewserver_dump_wm_text_v1" ? 30
                                                                                         : 28}}}};
    };
    transports.control = [&](const auto &, const Json &operation, int) {
        ++controls;

        if (operation.at("op") == "media_input") {
            ++dispatches;

            return Json{{"ok", true}, {"session_id", id}, {"accepted", true}, {"released", true}};
        }

        auto result = session->handle(operation);
        result["android_pid"] = changed_pid ? 124 : 123;

        return result;
    };
    guest->exchange = [&](const Json &connection, const Json &operation, int) {
        assert(connection.at("auth") == auth);

        if (operation.at("op") == "hello") {
            return Json{{"ok", true},
                        {"boot_id", changed_boot ? other_boot : boot},
                        {"observer_pid", 777},
                        {"parallel_surfaces", true},
                        {"observer_epoch", "observer"},
                        {"ui_scopes", Json::array({"all_attached"})}};
        }

        assert(operation.at("op") == "ui");
        ++ui_reads;
        last_ui = operation;
        // Every read, of one screen or several, asks for the attached-window tree.
        assert(operation.at("scope") == Json({{"windows", "all_attached"}}));

        if (!rejection.empty() && rejected_reads > 0) {
            --rejected_reads;

            return Json{{"schema", 1},
                        {"ok", false},
                        {"reason", rejection},
                        {"error_type", "IllegalStateException"}};
        }

        const bool parallel = operation.value("parallel_surfaces", false);
        Json surfaces = Json::array();

        for (const auto &name : operation.at("surfaces")) {
            auto slot = name == "media_primary" ? primary : name == "media_rear" ? rear : secondary;

            if (parallel) {
                slot.update({{"scope", "all_attached"},
                             {"clock_domain", "android_uptime_ms"},
                             {"started_uptime_ms", 101u},
                             {"completed_uptime_ms", 109u}});

                if (slot.contains("windows")) {
                    for (auto &window : slot.at("windows")) {
                        window["display_id"] = slot.at("display_id");
                    }
                }
            }

            surfaces.push_back(std::move(slot));
        }

        Json result{{"schema", 1},
                    {"ok", true},
                    {"observation_id", "observed-tree"},
                    {"observer_epoch", "observer"},
                    {"boot_id", boot},
                    {"observer_pid", 777},
                    {"started_uptime_ms", 100},
                    {"completed_uptime_ms", 110},
                    {"surfaces", surfaces}};

        if (parallel) {
            result["parallel_surfaces"] = true;
        }

        return result;
    };
    api::Api api(root, "unused-fixture", transports);
    auto request = Json{{"schema", 1},
                        {"request_id", "tree-test"},
                        {"op", "session.ui"},
                        {"profile", profile},
                        {"session", {{"id", id}}},
                        {"screens", Json::array({"primary", "secondary"})}};
    const auto expected_input = [](const Json &slot) {
        Json expected;

        for (const char *key : {"boot_id", "source_instance", "revision"}) {
            expected[key] = slot.at(key);
        }

        for (const char *key : {"id", "type", "layer", "bounds", "title", "package"}) {
            expected["window"][key] = slot.at("windows")[0].at(key);
        }

        for (const char *key :
             {"window_id", "resource_id", "package", "class", "bounds", "clipped_bounds"}) {
            expected["target"][key] = slot.at("nodes")[0].at(key);
        }

        return expected;
    };
    const auto check = [&](Json action, bool allowed, const char *sample = "fixture") {
        const auto sent = dispatches, reads = ui_reads;
        action["request_id"] = random_token();
        const auto before = controls;
        const auto outcome = api.call(action);
        const auto code = outcome.contains("error") && outcome.at("error").is_object()
                                  ? outcome.at("error").value("code", "missing")
                                  : "none";

        if (ui_reads != reads + 1 || dispatches != sent + (allowed ? 1 : 0) ||
            outcome.at("ok") != allowed || (!allowed && code != "TEST_INPUT_BLOCKED")) {
            std::cerr << "input fence sample=" << sample << " op=" << action.at("op")
                      << " allowed=" << allowed << " ok=" << outcome.at("ok") << " code=" << code
                      << " controls=" << controls - before << " reads=" << ui_reads - reads
                      << " dispatches=" << dispatches - sent << '\n';
        }

        assert(ui_reads == reads + 1 && dispatches == sent + (allowed ? 1 : 0));
        assert(outcome.at("ok") == allowed);

        if (!allowed) {
            assert(outcome.at("error").at("code") == "TEST_INPUT_BLOCKED");
        }
    };

    if (argc == 3) {
        // RootFilterTest passed these surfaces through both inventories and the real DUMP path.
        std::ifstream wire(argv[2]);
        const auto surfaces = Json::parse(wire);
        request["screens"] = {"primary"};
        const auto observe = [&](const char *sample) {
            primary = surfaces.at(sample);
            const auto slot = api.call(request).at("result").at("multimedia")[0];
            assert(slot.at("complete") == true && slot.at("windows").size() == 1 &&
                   slot.at("nodes").size() == 1 && slot.at("windows")[0].at("id") == "ab" &&
                   slot.at("windows")[0].at("layer") == 0);

            return expected_input(slot);
        };
        const auto ownership = random_token();
        write_private_json(directory / "automation-owner.json",
                           {{"schema", 1}, {"session_id", id}, {"ownership_id", ownership}});
        auto action = request;
        action.erase("screens");
        action["session"]["ownership_id"] = ownership;
        action["screen"] = "primary";
        auto gesture = action, drag = action;
        gesture.update({{"op", "input.gesture"},
                        {"points", Json::array({{{"x", 15}, {"y", 40}, {"at_ms", 0}},
                                                {{"x", 30}, {"y", 40}, {"at_ms", 20}}})}});
        drag.update({{"op", "input.drag"},
                     {"from", {{"x", 15}, {"y", 40}}},
                     {"to", {{"x", 30}, {"y", 40}}},
                     {"duration_ms", 64}});
        // Keep the original expected window and node, even when the neighbor appears later.
        const auto original = observe("hidden");
        gesture["expected"] = drag["expected"] = original;

        for (const char *name : {"rises", "falls", "above"}) {
            assert(observe(name) == original);
            check(gesture, false, name);
            check(drag, false, name);
        }

        primary = surfaces.at("cut");
        assert(primary.at("complete") == false && primary.at("partial_reason") == "dump_limit");
        check(gesture, false, "cut");
        check(drag, false, "cut");
        primary = surfaces.at("rises");
        auto miss = gesture;
        miss["points"][1]["x"] = 35;
        check(miss, true, "rises-miss");

        for (const char *name : {"below", "untouchable", "hidden", "other"}) {
            assert(observe(name) == original);
            check(gesture, true, name);
            check(drag, true, name);
        }

        // The terminal record of the closing session must not recreate the removed root.
        session.reset();
        std::filesystem::remove_all(root);
        std::cout << "Attached observer input: filtered roots and both WMS orders passed\n";

        return 0;
    }

    const auto media_error = [](const Json &response, int index = 0) {
        return response.at("result").at("multimedia")[index].at("error");
    };
    const auto result = api.call(request);
    assert(result.at("ok") == true && result.at("result").at("format") == "voyemu.session.ui.v1" &&
           last_ui.at("parallel_surfaces") == true);
    assert(result.at("result").at("session_id") == id &&
           result.at("result").at("multimedia")[0].at("android_pid") == 123);
    assert(result.at("result").at("complete") == false &&
           result.at("result").at("multimedia").size() == 2 &&
           result.at("result").at("cluster").is_null());
    assert(result.dump().find(auth) == std::string::npos &&
           !result.at("result").contains("connection"));
    auto single = request;
    single["screens"] = {"primary"};
    const auto single_result = api.call(single).at("result");
    assert(single_result.at("status") == "ready" && single_result.at("complete") == true &&
           single_result.at("atomic_ui_state") == false);
    // One primary screen reads the attached-window tree like the pair, without the parallel read;
    // the explicit all_attached scope selects the same read.
    assert(last_ui.at("scope") == Json({{"windows", "all_attached"}}) &&
           !last_ui.contains("parallel_surfaces"));
    {
        auto attached_single = single;
        attached_single["scope"] = "all_attached";
        assert(api.call(attached_single).at("ok") == true &&
               last_ui.at("scope") == Json({{"windows", "all_attached"}}) &&
               !last_ui.contains("parallel_surfaces"));
    }
    {
        const Json connection = {
                {"observer_id", id}, {"boot_id", boot}, {"observer_pid", 777}, {"api_level", 28}};
        auto private_ipc = transports;
        private_ipc.android = nullptr;
        unsigned exchanged = 0;
        private_ipc.control = [&](const auto &endpoint, const Json &operation, int timeout) {
            const auto name = operation.at("op");

            if (name == "ui_observer") {
                return Json{{"ok", true},
                            {"session_id", id},
                            {"android_pid", 123},
                            {"connection", connection}};
            }

            if (name == "ui_observer_exchange") {
                ++exchanged;
                assert(operation.at("connection") == connection &&
                       operation.at("session_id") == id);
                assert(timeout > 0 && operation.at("timeout_ms") == timeout);
                const auto &message = operation.at("message");
                assert(!message.contains("auth") && !connection.contains("port"));

                return Json{{"ok", true},
                            {"session_id", id},
                            {"observation", guest->exchange({{"auth", auth}}, message, timeout)}};
            }

            return transports.control(endpoint, operation, timeout);
        };
        api::Api through_supervisor(root, "unused-fixture", private_ipc);
        const auto result = through_supervisor.call(single);
        assert(result.at("ok") == true && result.at("result").at("status") == "ready" &&
               exchanged == 2);
        assert(result.dump().find(auth) == std::string::npos);
    }
    const auto &screen = single_result.at("multimedia")[0];
    assert(single_result.at("multimedia")[1].is_null() && single_result.at("cluster").is_null());
    assert(screen.at("source") == "android.ui" &&
           screen.at("source_clock_domain") == "android.uptime" && screen.at("boot_id") == boot);
    assert(!screen.contains("qnx_generation") && screen.at("host_interval").at("clock_id") == id);
    assert(screen.at("screen") == "primary" && screen.at("status") == "ok" &&
           screen.at("complete") == true && screen.at("windows").is_array());
    const auto &observed_node = screen.at("nodes")[0];
    assert(observed_node.at("id") == "1" && observed_node.at("parent").is_null() &&
           observed_node.at("visible") == true && observed_node.at("enabled") == true);
    auto targeted = request;
    targeted["screens"] = {"primary"};
    targeted["selector"] = {{"resource_id", "example:id/switch"}, {"package", "example"}};
    primary["nodes"][0]["package"] = "example";
    primary["nodes"][0]["parent"] = nullptr;
    primary["nodes"][0]["matched"] = true;
    primary["matched_count"] = 1;
    primary["selection"] = "resource_id_with_tree_context";
    auto selected = api.call(targeted);
    assert(selected.at("ok") == true &&
           selected.at("result").at("multimedia")[0].at("selector") == targeted.at("selector") &&
           !last_ui.contains("parallel_surfaces") &&
           last_ui.at("selector") == targeted.at("selector"));
    primary["nodes"] = Json::array();
    primary["matched_count"] = 0;
    assert(api.call(targeted).at("result").at("multimedia")[0].at("nodes").empty());
    primary["nodes"] = Json::array({node});
    primary["nodes"][0]["package"] = "example";
    primary["nodes"][0]["matched"] = true;
    primary["matched_count"] = 1;
    primary["nodes"][0]["resource_id"] = "example:id/unrelated";
    assert(media_error(api.call(targeted)).at("code") == "TREE_PROTOCOL");
    primary["nodes"][0]["resource_id"] = "example:id/switch";
    // The former Accessibility selection without tree context is no longer an observation form.
    primary["selection"] = "resource_id";
    assert(media_error(api.call(targeted)).at("code") == "TREE_PROTOCOL");
    primary.erase("matched_count");
    primary.erase("selection");
    primary["nodes"][0] = node;

    for (const auto &selector :
         {Json::object(), Json{{"resource_id", "not_a_resource"}},
          Json{{"resource_id", "example:id/switch"}, {"contains", "switch"}},
          Json{{"resource_id", "example:id/switch"}, {"package", "bad package"}}}) {
        auto malformed = targeted;
        malformed["selector"] = selector;
        const auto before = controls;
        assert(api.call(malformed).at("error").at("code") == "TEST_ARGUMENT" && controls == before);
    }

    single["screens"] = {"secondary"};
    assert(media_error(api.call(single), 1).at("code") == "TEST_UNSUPPORTED");
    {
        // The rear screen tree comes in screens, with every node labelled by the rear screen.
        auto rear_read = request;
        rear_read["screens"] = {"rear"};
        const auto observed = api.call(rear_read).at("result");
        const auto &rear_slot = observed.at("screens").at(0);
        assert(observed.at("status") == "ready" && observed.at("multimedia")[0].is_null() &&
               observed.at("multimedia")[1].is_null() &&
               last_ui.at("surfaces") == Json({"media_rear"}));
        assert(rear_slot.at("screen") == "rear" && rear_slot.at("status") == "ok" &&
               rear_slot.at("display_id") == 5 && rear_slot.at("nodes").size() == 1 &&
               rear_slot.at("nodes")[0].at("screen") == "rear");
        rear["nodes"][0]["screen"] = "secondary";
        const auto mislabelled = api.call(rear_read).at("result").at("screens").at(0);
        assert(mislabelled.at("status") == "unavailable" &&
               mislabelled.at("error").at("code") == "TREE_PROTOCOL" &&
               mislabelled.at("nodes").empty());
        rear["nodes"][0]["screen"] = "rear";
    }

    for (const auto &invalid : {Json{{"screens", {"primary", "primary"}}},
                                Json{{"screens", "primary"}}, Json{{"screens", {"media_primary"}}},
                                Json{{"screen", "primary"}, {"screens", {"primary"}}},
                                Json{{"surfaces", {"media_primary"}}},
                                Json{{"surface", "media_primary"}}, Json{{"timeout_ms", 0}}}) {
        auto malformed = request;
        malformed.update(invalid);
        const auto before = controls;
        assert(api.call(malformed).at("error").at("code") == "TEST_ARGUMENT" && controls == before);
    }

    {
        auto secondary_read = request;
        secondary_read.erase("screens");
        secondary_read["screen"] = "secondary";
        auto saved = secondary;
        secondary = primary;
        secondary["surface"] = "media_secondary";
        secondary["display_id"] = 7;
        secondary["sdk_display_id"] = 1;
        secondary["screen"] = "secondary";
        auto dynamic = api.call(secondary_read);
        assert(dynamic.at("ok") == true &&
               dynamic.at("result").at("multimedia")[1].at("display_id") == 7 &&
               dynamic.at("result").at("multimedia")[1].at("sdk_display_id") == 1 &&
               !dynamic.at("result").at("multimedia")[1].contains("surface"));
        secondary = saved;
    }

    // all_attached is the only UI scope; the former interactive Accessibility scope is rejected
    // before any guest read.
    for (const auto *scope : {"interactive", "interactive_extra"}) {
        auto invalid = request;
        invalid["scope"] = scope;
        const auto before = controls;
        const auto before_reads = ui_reads;
        assert(api.call(invalid).at("error").at("code") == "TEST_ARGUMENT" && controls == before &&
               ui_reads == before_reads);
    }

    {
        // One primary screen returns the attached-window tree with its bridge fields, editor
        // fields included, and its node and window IDs fence a later tap.
        const auto saved = primary;
        const auto ownership = random_token();
        write_private_json(directory / "automation-owner.json",
                           {{"schema", 1}, {"session_id", id}, {"ownership_id", ownership}});
        const auto attached_window = [](const char *window_id, int type, int order) {
            return Json{{"id", window_id},
                        {"type", type},
                        {"title", "Navigation"},
                        {"package", "example"},
                        {"display_id", 0},
                        {"layer", nullptr},
                        {"bounds", {0, 0, 1920, 720}},
                        {"frame", {0, 0, 1920, 720}},
                        {"wm_order", order},
                        {"wm_order_verified", true},
                        {"read_complete", true}};
        };
        auto field = node;
        field.update({{"id", "4ebc658:android.widget.EditText@1a"},
                      {"window_id", "4ebc658"},
                      {"package", "example"},
                      {"resource_id", "example:id/city"},
                      {"class", "android.widget.EditText"},
                      {"text", "Moscow"},
                      {"bridge_version", 1},
                      {"text_style", {{"current_text_color_argb", 4279383126u}}},
                      {"editor_status", "available"},
                      {"hint", "City"},
                      {"showing_hint", false},
                      {"selection_start", 1},
                      {"selection_end", 6},
                      {"selection_status", "available"},
                      {"selection_unit", "utf16"},
                      {"privacy",
                       {{"sensitive", false},
                        {"editable", true},
                        {"password", false},
                        {"input_type", 1}}},
                      {"actionable", false}});
        primary.update({{"scope", "all_attached"},
                        {"width", 1920},
                        {"height", 720},
                        {"source", "api28_viewserver_dump_wm_text_v1"},
                        {"windows", Json::array({attached_window("4ebc658", 1, 2),
                                                 attached_window("5dedd92", 2013, 9)})},
                        {"nodes", Json::array({field})}});
        primary["windows"][1]["view_hierarchy"] = "none";
        auto read = request;
        read["screens"] = {"primary"};
        const auto observed = api.call(read).at("result");
        const auto &slot = observed.at("multimedia")[0];
        const auto &editor = slot.at("nodes")[0];
        assert(observed.at("status") == "ready" && slot.at("scope") == "all_attached" &&
               slot.at("observer_source") == "api28_viewserver_dump_wm_text_v1");
        assert(editor.at("bridge_version") == 1 && editor.at("text") == "Moscow" &&
               editor.at("text_style").at("current_text_color_argb") == 4279383126u &&
               editor.at("editor_status") == "available" && editor.at("hint") == "City" &&
               editor.at("selection_start") == 1 && editor.at("selection_end") == 6 &&
               editor.at("selection_unit") == "utf16" &&
               editor.at("privacy").at("editable") == true);
        auto tap = request;
        tap["op"] = "input.tap";
        // Admission binds a request ID to one action, so every tap takes its own.
        tap["request_id"] = random_token();
        tap.erase("screens");
        tap["session"]["ownership_id"] = ownership;
        tap["screen"] = "primary";
        tap["x"] = 30;
        tap["y"] = 40;
        tap["expected"] = expected_input(slot);
        const auto before = dispatches;
        const auto accepted = api.call(tap);
        assert(accepted.at("ok") == true && dispatches == before + 1 &&
               last_ui.at("scope") == Json({{"windows", "all_attached"}}) &&
               last_ui.at("surfaces") == Json({"media_primary"}));
        assert(accepted.at("result").at("pre_dispatch_fenced") == true &&
               accepted.at("result").at("fence_scope") == "before_first_dispatch");
        // A window listed above the target covers the tap point and blocks the fenced tap.
        primary["windows"].push_back(attached_window("aa11bb2", 2002, 0));
        tap["request_id"] = random_token();
        assert(api.call(tap).at("ok") == false && dispatches == before + 1);
        // API 30: the transparent window appears only after session.ui. Its WMS frame
        // persists across both inventories of every fresh read, not in the visible stack.
        primary["windows"] = Json::array({attached_window("4ebc658", 1, 2)});
        primary["windows"][0]["layer"] = 0;
        primary["source"] = "api30_viewserver_dump_wm_text_v1";
        primary["input_blockers"] = Json::array();
        const auto observe = [&] {
            const auto initial = api.call(read).at("result").at("multimedia")[0];
            assert(initial.at("status") == "ok" && initial.at("complete") == true &&
                   initial.at("input_blockers") == primary.at("input_blockers") &&
                   initial.at("windows").size() == primary.at("windows").size());

            return expected_input(initial);
        };
        tap["expected"] = observe();
        auto gesture = tap;
        gesture.erase("x");
        gesture.erase("y");
        auto drag = gesture;
        gesture["op"] = "input.gesture";
        gesture["points"] = Json::array({{{"x", 15}, {"y", 40}, {"at_ms", 0}},
                                         {{"x", 30}, {"y", 40}, {"at_ms", 20}},
                                         {{"x", 45}, {"y", 40}, {"at_ms", 40}}});
        drag.update({{"op", "input.drag"},
                     {"from", {{"x", 15}, {"y", 40}}},
                     {"to", {{"x", 45}, {"y", 40}}},
                     {"duration_ms", 64}});
        std::ifstream wire(std::filesystem::path(__FILE__).parent_path() /
                           "input_blockers.fixture.json");
        const auto samples = Json::parse(wire);
        primary.update(samples.at("stable"));
        check(tap, false);
        check(gesture, false);
        check(drag, false);
        drag["from"]["x"] = 30;
        gesture["points"][0]["x"] = 30;
        check(drag, false);
        check(gesture, false);
        tap["x"] = 35;
        check(tap, true);
        // The final point may leave the target. Gestures do not send interpolated moves.
        auto outside = gesture;
        outside["points"] = Json::array(
                {{{"x", 15}, {"y", 40}, {"at_ms", 0}}, {{"x", 55}, {"y", 40}, {"at_ms", 20}}});
        check(outside, true);
        primary["input_blockers"] = nullptr;
        check(tap, false);
        primary["input_blockers"] = Json::array({{1, 25, 30, 25, 50}});
        check(tap, false);
        primary.erase("input_blockers");
        check(tap, false);
        tap["x"] = 30;
        primary["input_blockers"] = Json::array({{3, 25, 30, 35, 50}});
        check(tap, true);
        primary["input_blockers"] = Json::array();
        check(tap, true);
        check(drag, true);
        primary["nodes"][0]["clickable"] = false;
        primary["nodes"][0]["actionable_candidate"] = false;
        check(gesture, true);

        // These windows never overlap, but MOVE and UP can leave the target. The first
        // inventory puts the other window underneath, the second puts it on top.
        primary["nodes"][0] = field;
        primary["nodes"][0].update(
                {{"bounds", {10, 20, 20, 60}}, {"clipped_bounds", {10, 20, 20, 60}}});
        gesture["points"] = Json::array(
                {{{"x", 15}, {"y", 40}, {"at_ms", 0}}, {{"x", 30}, {"y", 40}, {"at_ms", 20}}});
        drag["from"]["x"] = 15;
        drag["to"]["x"] = 30;

        for (const bool visible : {false, true}) {
            auto first = attached_window("4ebc658", 1, 1);
            first.update({{"frame", {0, 0, 20, 720}},
                          {"bounds", {0, 0, 20, 720}},
                          {"layer", visible ? 1 : 0}});
            primary["windows"] = Json::array({first});

            if (visible) {
                auto second = attached_window("cd", 2002, 2);
                second.update(
                        {{"frame", {25, 30, 35, 50}}, {"bounds", {25, 30, 35, 50}}, {"layer", 0}});
                primary["windows"].push_back(second);
            }

            primary.update(samples.at(visible ? "visible" : "transparent"));
            gesture["expected"] = drag["expected"] = observe();
            check(gesture, false);
            check(drag, false);
            auto miss = gesture;
            miss["points"][1]["x"] = 35;
            check(miss, true);
            primary["input_order_after"] = {{"1", 7}};
            check(gesture, false);
            primary["input_order_after"]["2"] = 7;
            check(drag, false);
            primary["input_order_after"]["2"] = 8;
            check(gesture, true);
            check(drag, true);
            // Reversing the two samples must not turn an initially higher window into a pass.
            primary["input_order_after"] = {{"1", 2}, {"2", 1}};
            primary["windows"][0].update({{"wm_order", 2}, {"layer", 0}});

            if (visible) {
                primary["windows"][1].update({{"wm_order", 1}, {"layer", 1}});
            } else {
                primary["input_blockers"][0][0] = 1;
            }

            gesture["expected"] = drag["expected"] = observe();
            check(gesture, false);
            check(drag, false);
        }

        primary = saved;
    }
    {
        // A limit cuts only its screen: the slot stays partial with partial_reason, and the
        // stacking and WindowManager state of the attached windows reach the client unchanged.
        const auto saved = primary;
        auto cut = node;
        cut.update({{"id", "4ebc658:android.widget.Switch@1a"}, {"window_id", "4ebc658"}});
        const Json shade = {{"id", "4ebc658"},
                            {"type", 2040},
                            {"type_name", "NOTIFICATION_SHADE"},
                            {"display_id", 0},
                            {"layer", 3},
                            {"wm_order", 0},
                            {"wm_order_verified", true},
                            {"obscured", false},
                            {"occlusion", "unknown"},
                            {"read_complete", false},
                            {"node_count", 1},
                            {"partial_reason", "dump_limit"},
                            {"bounds", {0, 0, 1920, 720}}};
        auto covered = shade;
        covered.update({{"id", "5dedd92"},
                        {"type", 1},
                        {"type_name", "BASE_APPLICATION"},
                        {"layer", 2},
                        {"wm_order", 1},
                        {"occlusion", "covered_by_window"},
                        {"covered_by", "4ebc658"},
                        {"read_complete", true},
                        {"node_count", 0}});
        covered.erase("partial_reason");
        primary.update({{"scope", "all_attached"},
                        {"status", "partial"},
                        {"complete", false},
                        {"partial_reason", "dump_limit"},
                        {"width", 1920},
                        {"height", 720},
                        {"windows", Json::array({shade, covered})},
                        {"nodes", Json::array({cut})}});
        auto read = request;
        read["screens"] = {"primary"};
        const auto observed = api.call(read).at("result");
        const auto &slot = observed.at("multimedia")[0];
        assert(observed.at("status") == "partial" && observed.at("complete") == false &&
               slot.at("status") == "partial" && slot.at("partial_reason") == "dump_limit" &&
               slot.at("nodes").size() == 1);
        const auto &top = slot.at("windows")[0];
        assert(top.at("layer") == 3 && top.at("type_name") == "NOTIFICATION_SHADE" &&
               top.at("obscured") == false && top.at("partial_reason") == "dump_limit" &&
               top.at("node_count") == 1 &&
               top.at("bounds") == Json({{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 720}}));
        assert(slot.at("windows")[1].at("occlusion") == "covered_by_window" &&
               slot.at("windows")[1].at("covered_by") == "4ebc658");
        primary = saved;
    }
    {
        // A parallel read keeps the complete current tree of one screen when the guest rejects the
        // other: the rejected slot stays unavailable and names the guest reason as its error, and
        // the aggregate stays partial, so a rejected tree is neither returned nor called complete.
        const auto saved = secondary;
        auto rejected = Json{{"surface", "media_secondary"},
                             {"screen", "secondary"},
                             {"sdk_display_id", 1},
                             {"display_id", 1},
                             {"status", "unavailable"},
                             {"reason", "observer_unavailable"},
                             {"complete", false},
                             {"enumeration_complete", false},
                             {"nodes", Json::array()},
                             {"windows", Json::array()}};
        secondary = rejected;
        const auto both = api.call(request).at("result");
        assert(both.at("status") == "partial" && both.at("complete") == false &&
               last_ui.at("parallel_surfaces") == true);
        assert(both.at("multimedia")[0].at("status") == "ok" &&
               both.at("multimedia")[0].at("complete") == true &&
               !both.at("multimedia")[0].contains("error") &&
               !both.at("multimedia")[0].contains("error_code"));
        const auto &failed = both.at("multimedia")[1];
        assert(failed.at("status") == "unavailable" && failed.at("complete") == false &&
               failed.at("nodes").empty() && failed.at("windows").empty() &&
               failed.at("reason") == "observer_unavailable");
        assert(failed.at("error_code") == "TREE_REJECTED" &&
               failed.at("error").at("code") == "TREE_REJECTED" &&
               failed.at("error").at("retryable") == false &&
               failed.at("error").at("outcome") == "not_started" &&
               failed.at("error").at("message").get<std::string>().find(
                       "reason=observer_unavailable") != std::string::npos);
        // A guest deadline of one screen is a retryable unknown outcome, and no other guest text
        // reaches the error.
        rejected["reason"] = "deadline";
        secondary = rejected;
        const auto deadline = api.call(request).at("result").at("multimedia")[1];
        assert(deadline.at("status") == "unavailable" &&
               deadline.at("error_code") == "TREE_TIMEOUT_UNKNOWN" &&
               deadline.at("error").at("retryable") == true &&
               deadline.at("error").at("outcome") == "unknown");
        rejected["reason"] = "private guest text";
        rejected["error_type"] = "token_abc123";
        secondary = rejected;
        const auto sanitized = api.call(request).at("result").at("multimedia")[1];
        assert(sanitized.at("error_code") == "TREE_REJECTED" && !sanitized.contains("reason") &&
               !sanitized.contains("error_type") &&
               sanitized.at("error").at("message").get<std::string>().find("reason=") ==
                       std::string::npos &&
               sanitized.dump().find("private guest text") == std::string::npos &&
               sanitized.dump().find("token_abc123") == std::string::npos);
        rejected["reason"] = Json::array({"private"});
        rejected["cause_type"] = nullptr;
        secondary = rejected;
        const auto malformed = api.call(request).at("result").at("multimedia")[1];
        assert(malformed.at("error_code") == "TREE_REJECTED" && !malformed.contains("reason") &&
               !malformed.contains("cause_type") &&
               malformed.dump().find("private") == std::string::npos);
        // Without explicit screens a rejected screen keeps its error_code and has no error object.
        auto implicit = request;
        implicit.erase("screens");
        const auto brief = api.call(implicit).at("result").at("multimedia")[1];
        assert(brief.at("status") == "unavailable" && brief.at("error_code") == "TREE_REJECTED" &&
               !brief.contains("error"));
        secondary = saved;
    }
    {
        auto read = request;
        read["screens"] = {"primary"};
        const auto saved = primary;
        primary["nodes"][0]["visible"] = false;
        primary["nodes"][0]["actionable"] = false;
        primary["nodes"][0]["bounds"] = {10, 750, 50, 720};
        primary["nodes"][0]["clipped_bounds"] = {10, 720, 10, 720};
        const auto offscreen = api.call(read);
        assert(offscreen.at("ok") == true);
        assert(offscreen.at("result").at("multimedia")[0].at("nodes")[0].at("bounds").at(
                       "height") == 0);
        primary["nodes"][0]["bounds"] = {1968, 20, 1920, 60};
        assert(api.call(read).at("result").at("multimedia")[0].at("nodes")[0].at("bounds").at(
                       "width") == 0);
        primary["nodes"][0]["visible"] = true;
        assert(media_error(api.call(read)).at("code") == "TREE_PROTOCOL");
        primary["nodes"][0]["visible"] = false;
        primary["nodes"][0]["bounds"][0] = UINT64_MAX;
        assert(media_error(api.call(read)).at("code") == "TREE_PROTOCOL");
        primary = saved;
    }
    {
        const auto saved = primary;
        const auto ownership = random_token();
        write_private_json(directory / "automation-owner.json",
                           {{"schema", 1}, {"session_id", id}, {"ownership_id", ownership}});
        primary["status"] = "partial";
        primary["complete"] = false;
        primary["width"] = 1920;
        primary["height"] = 720;
        primary["display_epoch"] = "display";
        const std::string phone = "com.qinggan.bluetoothphone";
        Json w = {{"id", 8},           {"type", 2010},     {"bounds", {0, 0, 1920, 720}},
                  {"title", "Phone"},  {"package", phone}, {"read_complete", true},
                  {"root_id", "root"}, {"node_count", 2}};
        Json binding = {{"schema", 1},
                        {"basis", "api28_wms_process_viewdump_v1"},
                        {"boot_id", boot},
                        {"observer_epoch", "observer"},
                        {"display_epoch", "display"},
                        {"display_id", 0},
                        {"window_id", 8},
                        {"session_id", "session"},
                        {"session_pid", 2449},
                        {"session_uid", 1000},
                        {"owner_uid", 1000},
                        {"package", phone},
                        {"process_name", phone},
                        {"window_token", "token"},
                        {"window_client", "client"},
                        {"root_id", "root"},
                        {"node_count", 2},
                        {"wm_order", 0},
                        {"wm_order_verified", true},
                        {"read_complete", true},
                        {"process_verified", true},
                        {"current_focus", true},
                        {"touchable", true},
                        {"focusable", true},
                        {"visible", true},
                        {"has_surface", true},
                        {"drawn", true},
                        {"view_visible", true},
                        {"obscured", false}};
        w["verified_binding"] = binding;
        primary["windows"] = Json::array({w});
        auto answer = node;
        answer["id"] = "answer";
        answer["parent"] = "root";
        answer["package"] = phone;
        answer["resource_id"] = phone + ":id/answer_iv";
        answer["actionable"] = false;
        auto root_node = answer;
        root_node["id"] = "root";
        root_node["parent"] = nullptr;
        root_node["resource_id"] = "";
        root_node["clickable"] = false;
        primary["nodes"] = Json::array({answer, root_node});
        auto read = request;
        read.erase("screens");
        read["screen"] = "primary";
        read["scope"] = "all_attached";
        // Public identity must come from an actual observation, not a fixture-only projection.
        auto fresh = api.call(read);
        assert(fresh.at("ok") == true);
        const auto &tree = fresh.at("result");
        auto tap = request;
        tap["op"] = "input.tap";
        tap.erase("screens");
        tap["session"]["ownership_id"] = ownership;
        tap["screen"] = "primary";
        tap["scope"] = "all_attached";
        tap["selector"] = {{"resource_id", phone + ":id/answer_iv"}, {"package", phone}};
        Json identity;

        for (const char *key :
             {"id", "window_id", "resource_id", "package", "class", "bounds", "clipped_bounds"}) {
            identity[key] = tree.at("multimedia")[0].at("nodes")[0].at(key);
        }

        tap["expected"] = {{"boot_id", boot},
                           {"source_instance", "observer"},
                           {"revision", "observed-tree"},
                           {"window", tree.at("multimedia")[0].at("windows")[0]},
                           {"target", identity}};
        const auto before = dispatches;
        const auto accepted = api.call(tap);
        assert(accepted.at("ok") == true && dispatches == before + 1 &&
               last_ui.at("scope") == Json({{"windows", "all_attached"}}));
        assert(accepted.at("result").at("fence_scope") ==
                       "target_identity_geometry_before_first_dispatch" &&
               accepted.at("result").at("occlusion") == "unknown" &&
               accepted.at("result").at("touchability") == "unknown" &&
               accepted.at("result").at("input_coverage") == "unknown" &&
               accepted.at("result").at("atomic_ui_input") == false);
        primary["windows"][0]["verified_binding"]["session_pid"] = 2450;
        tap["request_id"] = random_token();
        assert(api.call(tap).at("ok") == false && dispatches == before + 1);
        primary = saved;
    }

    // A guest rejection names its fixed reason, such as a view server left by another observer.
    for (const char *reason :
         {"viewserver_owner_conflict", "window_list_incomplete", "wm_dump_failed"}) {
        rejection = reason;
        const auto rejected = media_error(api.call(request));
        assert(rejected.at("code") == "TREE_REJECTED" &&
               rejected.at("message").get<std::string>().find(std::string("reason=") + reason) !=
                       std::string::npos);
    }

    // A display of the read that changed its geometry during the read rejects only that read: the
    // next read within the deadline returns the current tree.
    {
        rejection = "display_changed";
        rejected_reads = 1;
        const auto reads = ui_reads;
        auto primary_read = request;
        primary_read["screens"] = {"primary"};
        const auto reread = api.call(primary_read).at("result");
        assert(reread.at("status") == "ready" && ui_reads == reads + 2);
        assert(reread.at("multimedia")[0].at("read_attempts") == 2 &&
               reread.at("multimedia")[0].at("transient_rejections").at("display_changed") == 1);
        rejected_reads = ~0u;
    }

    rejection.clear();
    changed_pid = true;
    assert(media_error(api.call(request)).at("code") == "TREE_STALE");
    changed_pid = false;
    changed_boot = true;
    assert(media_error(api.call(request)).at("code") == "TREE_STALE");
    changed_boot = false;
    primary["display_id"] = 1;
    assert(media_error(api.call(request)).at("code") == "TREE_PROTOCOL");
    primary["display_id"] = 0;
    primary["nodes"][0]["clipped_bounds"] = {10, 20, 10, 20};
    assert(media_error(api.call(request)).at("code") == "TREE_PROTOCOL");
    primary["nodes"][0] = node;
    primary["nodes"][0]["enabled"] = false;
    assert(media_error(api.call(request)).at("code") == "TREE_PROTOCOL");
    primary["nodes"][0] = node;
    primary["nodes"][0]["text_redacted"] = true;
    primary["nodes"][0]["text"] = "private-password";
    auto leak = api.call(request);
    assert(media_error(leak).at("code") == "TREE_PROTOCOL" &&
           leak.dump().find("private-password") == std::string::npos);
    primary["nodes"][0] = node;
    {
        auto attached = request;
        attached.erase("screens");
        attached["screen"] = "primary";
        attached["scope"] = "all_attached";
        primary["selection"] = "resource_id_with_tree_context";
        primary["matched_count"] = 1;
        primary["nodes"][0]["matched"] = true;
        primary["nodes"][0]["package"] = "example";
        auto context_node = node;
        context_node["id"] = "context";
        context_node["resource_id"] = "example:id/container";
        context_node["matched"] = false;
        context_node["actionable"] = false;
        context_node["clipped_bounds"] = nullptr;
        primary["nodes"].push_back(context_node);
        attached["selector"] = {{"resource_id", "example:id/switch"}, {"package", "example"}};
        auto context = api.call(attached);
        assert(context.at("ok") == true &&
               context.at("result").at("multimedia")[0].at("nodes").size() == 2);
        assert(context.at("result").at("multimedia")[0].at("nodes")[0].at("bounds") ==
               Json({{"x", 10}, {"y", 20}, {"width", 40}, {"height", 40}}));
        primary["nodes"][1]["text_redacted"] = true;
        primary["nodes"][1]["text"] = "must-not-leak-with-unknown-geometry";
        auto blocked = api.call(attached);
        assert(media_error(blocked).at("code") == "TREE_PROTOCOL" &&
               blocked.dump().find("must-not-leak") == std::string::npos);
        primary["nodes"] = Json::array({node});
        primary.erase("selection");
        primary.erase("matched_count");
    }
    Json metadata = {
            {"schema", 1},
            {"session_id", id},
            {"android_pid", 123},
            {"connection",
             {{"port", 23456u}, {"auth", auth}, {"boot_id", boot}, {"observer_pid", 777}}}};
    write_private_json(directory / "ui-observer.json", metadata);
    const auto cached_controls = controls;
    primary["nodes"][0]["text"] = "Fresh after metadata reuse";
    const auto cached = api.call(request);
    assert(cached.at("ok") == true && controls == cached_controls + 1);
    assert(cached.at("result").at("multimedia")[0].at("nodes")[0].at("text") ==
           "Fresh after metadata reuse");
    {
        const auto saved = secondary;
        secondary = primary;
        secondary["surface"] = "media_secondary";
        secondary["display_id"] = 1;
        const auto before = controls;

        for (const auto *screen : {"primary", "secondary", "primary"}) {
            auto read = request;
            read["screens"] = Json::array({screen});
            const auto observed = api.call(read);
            assert(observed.at("ok") == true &&
                   observed.at("result")
                                   .at("multimedia")[std::string_view(screen) == "primary" ? 0 : 1]
                                   .at("observer_pid") == 777);
        }

        assert(controls == before + 3); // Status fences only; no new ui_observer registration.
        secondary = saved;
    }
    changed_pid = true;
    assert(media_error(api.call(request)).at("code") == "TREE_STALE");
    changed_pid = false;
    changed_boot = true;
    assert(media_error(api.call(request)).at("code") == "TREE_STALE");
    changed_boot = false;
    metadata["session_id"] = random_token();
    write_private_json(directory / "ui-observer.json", metadata);
    const auto wrong_session_controls = controls;
    assert(media_error(api.call(request)).at("code") == "TREE_STALE" &&
           controls == wrong_session_controls);
    std::filesystem::remove(directory / "ui-observer.json");
    auto old = request;
    old["op"] = "output.hierarchy";
    assert(api.call(old).at("error").at("code") == "TEST_UNSUPPORTED");
    {
        write_private_json(
                directory / "ui-observer.json",
                {{"schema", 1},
                 {"session_id", id},
                 {"android_pid", 123},
                 {"connection",
                  {{"port", 23456u}, {"auth", auth}, {"boot_id", boot}, {"observer_pid", 777}}}});
        unsigned recoveries = 0;
        bool persistent = false, boot_switched = false;
        api::Transports recovery;
        auto reconnecting = std::make_shared<api::ScriptedGuestAndroid>();
        recovery.android = reconnecting;
        reconnecting->owner = [&](const Json &, bool recover, int timeout) {
            assert(recover && timeout > 0 && timeout <= 5000);
            ++recoveries;

            return Json{{"ok", true},
                        {"session_id", id},
                        {"android_pid", 123},
                        {"connection",
                         {{"port", 23457u},
                          {"auth", auth},
                          {"boot_id", boot_switched ? other_boot : boot},
                          {"observer_pid", 778}}}};
        };
        recovery.control = [&](const auto &, const Json &operation, int timeout) {
            assert(timeout > 0 && timeout <= 5000);
            assert(operation.at("op") == "status");
            auto value = session->handle(operation);
            value["android_pid"] = 123;

            return value;
        };
        reconnecting->exchange = [&](const Json &connection, const Json &operation, int) {
            if (connection.at("observer_pid") == 777 || persistent) {
                throw std::runtime_error("TREE_TRANSPORT_UNKNOWN: observer disconnected");
            }

            if (operation.at("op") == "hello") {
                return Json{{"ok", true}, {"boot_id", boot}, {"observer_pid", 778}};
            }

            return Json{{"schema", 1},
                        {"ok", true},
                        {"observation_id", "fresh-after-reconnect"},
                        {"boot_id", boot},
                        {"observer_pid", 778},
                        {"surfaces", Json::array({primary})}};
        };
        api::Api recovered(root, "unused", recovery);
        auto read = request;
        read["screens"] = {"primary"};
        auto repaired = recovered.call(read);
        assert(repaired.at("ok") == true &&
               repaired.at("result").at("multimedia")[0].at("observer_pid") == 778 &&
               recoveries == 1);
        assert(repaired.dump().find(auth) == std::string::npos);
        persistent = true;
        auto failed = recovered.call(read);
        assert(failed.at("ok") == true &&
               media_error(failed).at("code") == "TREE_TRANSPORT_UNKNOWN" &&
               media_error(failed).at("retryable") == true &&
               media_error(failed).at("outcome") == "unknown" && recoveries == 2);
        persistent = false;
        boot_switched = true;
        assert(media_error(recovered.call(read)).at("code") == "TREE_STALE" && recoveries == 3);
    }
    // The terminal record of the closing session must not recreate the removed root.
    session.reset();
    std::filesystem::remove_all(root);
    std::cout << "UI tree host contract: fences, surfaces, privacy and read-only access passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}

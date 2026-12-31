#include "cli_commands.hpp"
#include "base_image.hpp"
#include "export_kit.hpp"
#include "fetch.hpp"
#include "import_scope.hpp"
#include "machine_lock.hpp"
#include "os/path_encoding.hpp"
#include "pinned_asset.hpp"
#include "source_selection.hpp"
#include "vehicle_capture.hpp"

namespace voyemu::cli {
int test_command(const Arguments &args) {
    if (args.root.empty()) {
        throw VoyemuError("TEST_ROOT", "explicit runtime root required");
    }

    Json input;

    if (!args.request_file.empty() && args.request_file != "-") {
        input = voyemu::read_private_json(args.request_file);
    } else {
        std::string body;
        char c;

        while (std::cin.get(c)) {
            if (body.size() >= 128 * 1024) {
                throw VoyemuError("TEST_ARGUMENT", "JSON input exceeds 128 KiB");
            }

            body += c;
        }

        input = Json::parse(body, nullptr, false);

        if (input.is_discarded()) {
            throw VoyemuError("TEST_ARGUMENT", "malformed JSON input");
        }
    }

    voyemu::api::Api api(args.root, voyemu::os::executable_path());
    auto response = api.call(input);
    std::cout << response.dump() << '\n';

    return voyemu::api::result_exit_code(response);
}

int list_command(const Arguments &args, const Emit &emit) {
    auto bundled = voyemu::embedded_profile_names();
    std::set<std::string> names(bundled.begin(), bundled.end());

    if (!args.root.empty()) {
        for (const auto &name : voyemu::native_profile_names(args.root)) {
            names.insert(name);
        }
    }

    emit(Json(std::vector<std::string>(names.begin(), names.end())));

    return 0;
}

namespace {
// The free space that deps and fetch keep beyond what each download or extraction needs; build
// keeps the larger reserve of machine preparation.
constexpr std::uint64_t preparation_margin = 2ULL << 30, build_margin = 20ULL << 30;

// The build target of deps and build follows the host ABI; another target selected with --target
// runs its guest in software translation, which the command reports before any work.
ProfileTargetSelection build_target_for(const Arguments &args) {
    const auto file = args.root / "profiles" / args.profile / "profile.json";
    const auto declaration = std::filesystem::exists(file)
                                     ? authoring_profile(args.root, args.profile)
                                     : embedded_profile(args.profile).at("definition");
    auto selection = select_profile_target(declaration, args.build_target, os::host_android_abi);

    if (selection.translated) {
        progress::report(
                "target_translated",
                {{"target", selection.name},
                 {"abi",
                  declaration.at("targets").at(selection.name).at("guestAbi").get<std::string>()},
                 {"host_abi", std::string(os::host_android_abi)}});
    }

    return selection;
}
} // namespace

int deps_command(const Arguments &args, const Emit &emit) {
    // An unknown profile fails as in fetch, before any download.
    if (!args.profile.empty() &&
        !std::filesystem::exists(args.root / "profiles" / args.profile / "profile.json")) {
        (void)voyemu::embedded_profile(args.profile);
    }

    const auto target = args.profile.empty() ? std::string{} : build_target_for(args).name;

    // Each step ends with one line: already installed when the step reported nothing, installed
    // after its downloads and extractions.
    progress::Steps steps;
    const auto step = [&steps](std::string_view name, const auto &work, bool new_block = true) {
        steps.begin(new_block);
        auto value = work();
        steps.end(name);

        return value;
    };

    // Hashing every file of an installed SDK takes seconds.
    progress::block();

    if (std::filesystem::exists(args.root / ".local/toolchains/native-sdk")) {
        progress::report("sdk_verify");
    }

    Json result;
    {
        const InstallationLocks locks(args.root, qnx_host_unavailable(args.root).empty()
                                                         ? InstallationLocks::Scope::deps
                                                         : InstallationLocks::Scope::sdk);
        result = step(
                "sdk",
                [&] {
                    return voyemu::install_native_dependencies(args.root, args.offline,
                                                               preparation_margin, &locks);
                },
                false);

        // While the QNX engine of this host is pending or its release asset is not published, deps
        // reports it unavailable and machines run without the cluster.
        try {
            result["qnx_host"] = step("qnx_host", [&] {
                const auto engine = voyemu::install_qnx_host(args.root, args.offline,
                                                             preparation_margin, &locks);

                // Revalidate the installed engine under the factory lock. A replaced CLI or a
                // moved engine can invalidate managed bindings even when the file exists.
                (void)voyemu::ensure_qnx_host_bindings(args.root, voyemu::QnxEngineMode::Installed,
                                                       &locks);

                return engine;
            });
        } catch (const std::runtime_error &error) {
            const std::string_view message = error.what();

            if (!message.starts_with("QNX_HOST_ASSET_MISSING:") &&
                !message.starts_with("ASSET_MISSING:")) {
                throw;
            }

            result["qnx_host"] = {{"status", "unavailable"}, {"reason", error.what()}};
        }
    }

    if (voyemu::profile_has_android_base(args.root, args.profile, target)) {
        result["guest_base"] = step("guest_base", [&] {
            return voyemu::prepare_portable_base(args.root, args.profile, args.offline,
                                                 preparation_margin, target);
        });
    }

    // A selected build target needs a pinned helper that supports profile targets.
    voyemu::require_java_helper_target(voyemu::embedded_toolchain_manifest().at("javaHelper"),
                                       !target.empty());
    // The Java runtime of preparation; offline without its cached asset, deps reports it
    // unavailable.
    try {
        result["java_runtime"] =
                step("java_runtime", [&] {
                    return voyemu::install_java_runtime(
                            args.root, voyemu::embedded_toolchain_manifest().at("javaRuntime"),
                            args.offline, preparation_margin);
                }).string();
    } catch (const std::runtime_error &error) {
        const std::string_view message = error.what();

        if (!message.starts_with("DOWNLOAD_OFFLINE:")) {
            throw;
        }

        result["java_runtime"] = {{"status", "unavailable"}, {"reason", error.what()}};
    }

    // The Java helper runs on the Java runtime; offline without its cached asset or that of the
    // runtime, deps reports preparation unavailable.
    try {
        // A pinned helper that cannot check the signing identity never prepares.
        voyemu::require_java_helper_signing(voyemu::embedded_toolchain_manifest().at("javaHelper"));
        result["java_preparation"] = step("java_tools", [&] {
                                         return voyemu::ensure_java_preparation_tools(
                                                 args.root, args.offline, preparation_margin);
                                     }).receipt;
        result["preparation_tools_ready"] = true;
    } catch (const std::exception &error) {
        const std::string_view message = error.what();

        if (!(message.starts_with("JAVA_HELPER_ASSET_MISSING:") ||
              message.starts_with("DOWNLOAD_OFFLINE:"))) {
            throw;
        }

        result["java_preparation"] = {{"status", "unavailable"}, {"reason", error.what()}};
        result["preparation_tools_ready"] = false;
    }

    // The CI-built guest Java, component resources and UI observer that build reads; offline
    // without the cached asset, deps reports preparation unavailable.
    try {
        result["android_java"] =
                step("guest_java", [&] {
                    return voyemu::install_android_java(
                            args.root, voyemu::embedded_toolchain_manifest().at("androidJava"),
                            args.offline, preparation_margin);
                }).string();
    } catch (const std::runtime_error &error) {
        const std::string_view message = error.what();

        if (!message.starts_with("DOWNLOAD_OFFLINE:")) {
            throw;
        }

        result["android_java"] = {{"status", "unavailable"}, {"reason", error.what()}};
        result["preparation_tools_ready"] = false;
    }

    emit(result);

    return 0;
}

int export_command(const Arguments &args, const Emit &emit) {
    // An unknown profile fails as build does, before any work.
    if (!std::filesystem::exists(args.root / "profiles" / args.profile / "profile.json")) {
        (void)voyemu::embedded_profile(args.profile);
    }

    // export starts from the original inputs: an owner update archive or a vehicle, never a
    // machine or another kit.
    const auto source = cli::select_command_source(args.source, false);
    const ImportIntermediates intermediates(args.root, args.profile);
    // The kit destination of this profile is checked before the vehicle tools: a command that
    // cannot write its output makes no adb call at all.
    const auto destination = args.export_output / args.profile;

    if (!std::filesystem::is_directory(args.export_output)) {
        throw LocalizedError("EXPORT_OUTPUT", "error.export_parent",
                             {{"path", progress::path_text(args.export_output)}});
    }

    if (std::filesystem::exists(std::filesystem::symlink_status(destination))) {
        throw LocalizedError("EXPORT_OUTPUT", "error.export_exists",
                             {{"kit", progress::path_text(destination)}});
    }

    // Offline mode never reaches adb: the mode is reported before any tool, without a call.
    std::string serial;

    if (source.kind == cli::SourceSelection::Kind::Device) {
        if (args.offline) {
            throw LocalizedError("FETCH_SERIAL", "error.source_offline_vehicle");
        }

        const auto adb = voyemu::vehicle_adb_tool(args.root, preparation_margin, args.profile);
        serial = cli::resolve_command_device(adb, args.root, source.device);
    }

    auto imported = voyemu::fetch_native_inputs(
            args.root, args.profile, args.offline, serial, preparation_margin,
            source.kind == cli::SourceSelection::Kind::UpdateArchive ? source.path
                                                                     : std::filesystem::path{});

    // The kit is written from the imports of this command before the intermediates go: the
    // exported directory stands alone, and this build removes only the imports it created.
    imported["kit"] = voyemu::write_exported_kit(args.root, args.profile, destination)
                              .at("kit")
                              .get<std::string>();

    // The summary names the profile by its title and the kit that its command wrote.
    imported["profile_name"] = voyemu::profile_display_name(args.root, args.profile);
    emit(imported);

    return 0;
}

int build_command(const Arguments &args, const Emit &emit) {
    // An unknown profile fails before any source resolution or work.
    if (!std::filesystem::exists(args.root / "profiles" / args.profile / "profile.json")) {
        (void)voyemu::embedded_profile(args.profile);
    }

    // The target report and its warnings come first; the source resolves after them and before
    // any preparation.
    const auto selection = build_target_for(args);

    // The one explicit source of the build: a fetch kit read in place, a local owner update
    // archive, or a vehicle over adb. A missing or wrong source stops before any preparation;
    // nothing falls back to the environment, retained imports or another profile.
    const auto source = cli::select_command_source(args.source, true);
    std::filesystem::path update;
    std::string serial;
    const auto kit = source.kind == SourceSelection::Kind::FetchKit
                             ? resolve_fetch_kit(source.path, args.profile)
                             : std::filesystem::path{};
    const ImportIntermediates intermediates(args.root, args.profile, kit);

    switch (source.kind) {
    case cli::SourceSelection::Kind::FetchKit:
        break;
    case cli::SourceSelection::Kind::UpdateArchive:
        update = source.path;
        break;
    case cli::SourceSelection::Kind::Device:
        // Offline mode never reaches adb: the mode is reported before any tool, without a call.
        if (args.offline) {
            throw LocalizedError("FETCH_SERIAL", "error.source_offline_vehicle");
        }

        break;
    }

    const auto &selected = selection.name;
    const auto definition = authoring_profile(args.root, args.profile, selected);

    // A profile that declares no cluster, without profile-qnx.json or with only the draft of a
    // vehicle capture, has no cluster, and without an installable QNX engine the default build
    // prepares the machine without the cluster; an explicit --cluster=on stops at the engine.
    const bool declared_cluster =
            voyemu::profile_declares_cluster(args.root / "profiles" / args.profile);
    const auto unavailable = args.cluster_explicit || !args.multimedia || !declared_cluster
                                     ? std::string{}
                                     : voyemu::qnx_host_unavailable(args.root);
    const bool cluster = args.cluster && (args.cluster_explicit || declared_cluster) &&
                         unavailable.empty();
    const auto started = std::chrono::steady_clock::now();

    const auto default_name = profile_target_machine_name(args.profile, selection);
    const auto identity = args.machine.selected || default_name == args.profile
                                  ? args.machine
                                  : machine_identity(args.profile, default_name);
    const auto target = args.root / "machines" / identity.name;
    const auto machine = progress::path_text(target);

    // Only --force changes an existing machine, and it needs one.
    if (std::filesystem::exists(std::filesystem::symlink_status(target)) != args.force_existing) {
        if (args.force_existing) {
            throw LocalizedError("MACHINE_PATH", "error.machine_missing");
        }

        throw LocalizedError("PROFILE_BUILD", "error.machine_exists", {{"machine", machine}});
    }

    // Keep one physical lease across all publications of a combined upgrade.
    std::optional<StoppedMachineLock> upgrade;

    if (args.force_existing) {
        upgrade.emplace(target);
    }

    if (source.kind == cli::SourceSelection::Kind::Device) {
        serial = cli::resolve_command_device(
                voyemu::vehicle_adb_tool(args.root, build_margin, args.profile), args.root,
                source.device);
    }

    // The header names the machine, its subsystems and the space that preparation keeps free.
    progress::block();

    if (!selected.empty()) {
        progress::report("build_target",
                         {{"target", selected},
                          {"abi", definition.at("target").at("guestAbi").get<std::string>()},
                          {"machine", machine}});
    }

    progress::report("build_plan", {{"machine", machine},
                                    {"scope", message(progress::language(),
                                                      cluster ? "progress.scope_both"
                                                              : "progress.scope_android")}});
    progress::report("build_space",
                     {{"required", progress::size_text(build_margin, progress::language())},
                      {"free", progress::size_text(std::filesystem::space(args.root).available,
                                                   progress::language())}});

    // Without hardware acceleration the cold boot of the cluster takes hours.
    if (cluster && voyemu::host_qnx_engine != voyemu::QnxEngine::hvf) {
        progress::report("build_tcg");
    }

    auto result = voyemu::build_profile(
            args.root, args.profile, identity, args.offline,
            [] {
                return interrupted.load();
            },
            cluster, args.multimedia, voyemu::os::executable_path(), args.reuse_qnx,
            args.reuse_qnx_sha256, args.reuse_qnx_source, selected, update, serial);

    if (!unavailable.empty()) {
        result["qnx_host"] = {{"status", "unavailable"},
                              {"reason", "QNX_HOST_ASSET_MISSING: " + unavailable}};
    }

    // The summary names the machine as the header did, and the time the build took.
    result["machine_seed"] = machine;
    result["machine_updated"] = args.force_existing;
    result["build_seconds"] = std::chrono::duration_cast<std::chrono::seconds>(
                                      std::chrono::steady_clock::now() - started)
                                      .count();
    emit(result);

    return (cluster && args.multimedia
                    ? result.value("profile_ready", false)
                    : result.value("machine_ready", false) &&
                              (args.multimedia ? result.value("android_ready", false)
                                               : result.value("cluster_ready", false)))
                   ? 0
                   : 3;
}

int check_command(const Arguments &args, const Emit &emit) {
    const auto prepared = voyemu::profile_launch_directory(args.root, args.profile, args.machine);
    Json portable, activation = Json::object();
    bool audit_cached_launch = true, current_seed = false;

    if (voyemu::portable_runtime_available(args.root, args.profile, args.machine,
                                           args.machine_path)) {
        portable = voyemu::inspect_portable_runtime(args.root, args.profile, args.machine,
                                                    args.machine_path);

        if (portable.contains("unpublished_assets")) {
            throw voyemu::VoyemuError(
                    "ASSET_UNPUBLISHED",
                    "the machine uses locally built assets that CI has not published; build it "
                    "again after CI publishes their pins");
        }

        const auto seed = args.machine_path.empty() ? args.root / "machines" / args.machine.name
                                                    : args.machine_path;

        if (voyemu::ordinary_native_launch_file(prepared / "activation.json")) {
            activation = voyemu::read_private_json(prepared / "activation.json");
            const auto manifest_sha = voyemu::sha256_file(seed / "runtime.json");
            const bool foreign_host = voyemu::portable_configuration_from_other_host(
                    activation, args.root, args.profile, args.machine, seed, manifest_sha);
            const bool same_manifest = activation.value("manifest_sha256", std::string{}) ==
                                       manifest_sha;
            const bool relocated = !foreign_host && same_manifest &&
                                   activation.value("schema", 0) == 1 &&
                                   !voyemu::portable_configuration_relocated_from(
                                            activation, args.profile, args.machine, seed)
                                            .empty();
            audit_cached_launch = !foreign_host && !relocated;
            current_seed = activation.value("kind", std::string{}) == "runtime-configuration" &&
                           activation.value("profile", std::string{}) == args.profile &&
                           voyemu::canonical_machine_name(
                                   args.profile, activation.value("machine", std::string{})) ==
                                   args.machine.name &&
                           activation.value("seed", std::string{}) == path_utf8(seed) &&
                           same_manifest;
        }
    }

    if (audit_cached_launch) {
        if (voyemu::ordinary_native_launch_file(prepared / "android-launch.json") &&
            !(current_seed && activation.value("android_rebind_pending", false))) {
            auto launch = voyemu::read_private_json(prepared / "android-launch.json");
            voyemu::normalize_ready_android_adb(launch);
            voyemu::audit_launch_pins(launch);
        }

        if ((portable.is_null() || portable.contains("qnx")) &&
            voyemu::ordinary_native_launch_file(prepared / "cluster-launch.json") &&
            !(current_seed && activation.value("cluster_rebind_pending", false))) {
            voyemu::audit_launch_pins(voyemu::read_private_json(prepared / "cluster-launch.json"));
        }
    }

    Json output{{"profile", args.profile},
                {"root", path_utf8(args.root)},
                {"native_runtime", true},
                {"android_launch_spec",
                 !portable.is_null() ||
                         voyemu::ordinary_native_launch_file(prepared / "android-launch.json")},
                {"cluster_launch_spec",
                 portable.is_null()
                         ? voyemu::ordinary_native_launch_file(prepared / "cluster-launch.json")
                         : portable.contains("qnx")},
                {"runs_started", false}};

    if (const auto unavailable = voyemu::qnx_host_unavailable(args.root); !unavailable.empty()) {
        output["qnx_host"] = {{"status", "unavailable"},
                              {"reason", "QNX_HOST_ASSET_MISSING: " + unavailable}};
    }

    for (const auto &bundled : voyemu::embedded_profile_catalog()) {
        if (bundled.at("id") == args.profile) {
            output["preparation"] = voyemu::declared_patch_plan(bundled.at("definition"));
        }
    }

    emit(output);

    return output["android_launch_spec"].get<bool>() ? 0 : 3;
}
} // namespace voyemu::cli

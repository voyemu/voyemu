#include "check.hpp"
#include "machine_preparation_internal.hpp"
#include "profile_identity.hpp"
#include "profile_originals.hpp"
#include "selinux_assembly.hpp"

#include <algorithm>
#include <array>
#include <regex>

// Builds the ODM SELinux layer of a guest whose profile installs the unchanged SELinux files of the
// machine: the emulator and Voyemu additions, their contexts, the emulator signers and a policy
// compiled over every partition, so init loads the machine policy plus only these additions.
namespace voyemu::machine_preparation_detail {
namespace {
// The emulator files the layer keeps, captured before the machine files replace them.
constexpr std::array<std::pair<const char *, const char *>, 5> emulator_inputs{
        {{"policy", "/vendor/etc/selinux/vendor_sepolicy.cil"},
         {"public", "/vendor/etc/selinux/plat_pub_versioned.cil"},
         {"file_contexts", "/vendor/etc/selinux/vendor_file_contexts"},
         {"property_contexts", "/vendor/etc/selinux/vendor_property_contexts"},
         {"signers", "/system/etc/selinux/plat_mac_permissions.xml"}}};
constexpr const char *vendor_file_contexts = "/vendor/etc/selinux/vendor_file_contexts";
constexpr const char *vendor_property_contexts = "/vendor/etc/selinux/vendor_property_contexts";

// The SELinux files of one Android API as its init and libselinux read them.
struct Layout {
    // The mapping version of the vendor policy.
    std::string version;
    // The policy of every partition of the machine in the order init compiles it.
    std::vector<std::string> policies;
    std::vector<std::string> file_contexts, property_contexts;
    // The partition identities the precompiled policy must match, named as init reads them.
    std::vector<std::pair<std::string, std::string>> identities;
    // The directory the layer is written to; init reads it as /odm/etc/selinux.
    std::string odm;
    // The partitions whose files take the labels of the machine contexts.
    std::vector<std::string> relabel;
    // Whether the system partitions mount read-only on each boot until adb remount.
    bool remount;
    // Whether init reads odm_property_contexts; the API 28 init reads only the platform and
    // vendor property contexts, so the layer appends its properties to the vendor file.
    bool odm_properties;
    // Base files that must keep their pinned bytes, since init compiles with this compiler.
    std::vector<std::string> pinned;
};

const Json *layer_request(const Json &profile) {
    const auto &android = profile.at("android");

    if (!android.contains("selinux_layer")) {
        return nullptr;
    }

    const auto api = android_candidate_api(profile);
    need(api == 28 || api == 30, "ODM SELinux layer requires API28 or API30");

    return &android.at("selinux_layer");
}

const Layout &layout(const Json &profile) {
    static const Layout api28{
            "28.0",
            {"/system/etc/selinux/plat_sepolicy.cil", "/system/etc/selinux/mapping/28.0.cil",
             "/vendor/etc/selinux/plat_pub_versioned.cil",
             "/vendor/etc/selinux/vendor_sepolicy.cil"},
            {"/system/etc/selinux/plat_file_contexts"},
            {"/system/etc/selinux/plat_property_contexts",
             "/vendor/etc/selinux/vendor_property_contexts"},
            {{"/system/etc/selinux/plat_and_mapping_sepolicy.cil.sha256",
              "precompiled_sepolicy.plat_and_mapping.sha256"}},
            // The API 28 base links /odm/etc to /vendor/odm/etc, which its vendor image lacks.
            "/vendor/odm/etc/selinux/",
            {"/system", "/vendor"},
            true,
            false,
            {"/system/bin/secilc", "/init"}};
    static const Layout api30{
            "30.0",
            {"/system/etc/selinux/plat_sepolicy.cil", "/system/etc/selinux/mapping/30.0.cil",
             "/system/system_ext/etc/selinux/system_ext_sepolicy.cil",
             "/system/system_ext/etc/selinux/mapping/30.0.cil",
             "/system/product/etc/selinux/product_sepolicy.cil",
             "/system/product/etc/selinux/mapping/30.0.cil",
             "/vendor/etc/selinux/plat_pub_versioned.cil",
             "/vendor/etc/selinux/vendor_sepolicy.cil"},
            {"/system/etc/selinux/plat_file_contexts",
             "/system/system_ext/etc/selinux/system_ext_file_contexts",
             "/system/product/etc/selinux/product_file_contexts"},
            {"/system/etc/selinux/plat_property_contexts",
             "/system/system_ext/etc/selinux/system_ext_property_contexts",
             "/system/product/etc/selinux/product_property_contexts",
             "/vendor/etc/selinux/vendor_property_contexts"},
            {{"/system/etc/selinux/plat_sepolicy_and_mapping.sha256",
              "precompiled_sepolicy.plat_sepolicy_and_mapping.sha256"},
             {"/system/system_ext/etc/selinux/system_ext_sepolicy_and_mapping.sha256",
              "precompiled_sepolicy.system_ext_sepolicy_and_mapping.sha256"},
             {"/system/product/etc/selinux/product_sepolicy_and_mapping.sha256",
              "precompiled_sepolicy.product_sepolicy_and_mapping.sha256"}},
            "/odm/etc/selinux/",
            {"/system", "/system_ext", "/product", "/vendor", "/odm"},
            // Android 11 mounts the remount overlay of the system partitions read-only on every
            // boot until adb remount; the relabel of the layer needs it writable as on API 28.
            true,
            true,
            {}};

    return android_candidate_api(profile) == 28 ? api28 : api30;
}

std::filesystem::path layer_folder(const Candidate &c) {
    return c.stage / "selinux-layer";
}

std::string pull(Candidate &c, const std::string &source, const std::filesystem::path &file) {
    c.adbd({"pull", source, file.string()});
    need(std::filesystem::file_size(file) > 0 && std::filesystem::file_size(file) <= 16ULL << 20,
         "bounded SELinux input required: " + source);

    return text(file, 16ULL << 20);
}

std::vector<std::string> excluded_file_keys(const Json &request) {
    std::vector<std::string> keys;

    for (const auto &key : request.value("exclude_file_contexts", Json::array())) {
        keys.push_back(key.get<std::string>());
    }

    return keys;
}

// The Voyemu parts a profile selects by name in android.selinux_layer.additions, plus the rooted UI
// observer part of its feature, read from the authoring profiles. A part is NAME.cil with optional
// NAME.file_contexts and NAME.property_contexts.
struct VoyemuParts {
    std::string policy, file_contexts, property_contexts;
};

VoyemuParts voyemu_parts(const Candidate &c, const Json &profile, const Json &request) {
    std::vector<std::string> names;

    for (const auto &name : request.value("additions", Json::array())) {
        names.push_back(name.get<std::string>());
        need(std::regex_match(names.back(), std::regex("[a-z0-9]+(-[a-z0-9]+)*")),
             "Voyemu SELinux part name required");
    }

    if (profile_feature(profile, "ui_observer_root_accessibility")) {
        names.push_back("ui-observer-root-accessibility");
    }

    const auto folder = c.root / "profiles/common/selinux";
    VoyemuParts parts;

    for (const auto &name : names) {
        parts.policy += text(folder / (name + ".cil"), 1ULL << 20) + "\n";

        for (auto [suffix, target] : {std::pair{".file_contexts", &parts.file_contexts},
                                      std::pair{".property_contexts", &parts.property_contexts}}) {
            if (std::filesystem::exists(folder / (name + suffix))) {
                *target += text(folder / (name + suffix), 1ULL << 20);
            }
        }
    }

    return parts;
}

// Contexts the layer adds whose keys no machine file declares, failing on a collision.
std::string voyemu_contexts(SelinuxContexts kind, const std::string &additions,
                            const std::vector<std::string_view> &machine,
                            const std::vector<std::string_view> &policies) {
    const auto layer = odm_contexts_layer(kind, additions, machine, policies);

    need(layer.dropped == 0, "Voyemu SELinux context collides with the machine");

    return layer.text;
}

void publish(Candidate &c, const std::filesystem::path &source, const std::string &target,
             const std::string &artifact, std::vector<Installed> &installed) {
    const auto temporary = target + ".voyemu-pending";

    c.shell({"mkdir", "-p", std::filesystem::path(target).parent_path().generic_string()});
    c.adbd({"push", source.string(), temporary});
    c.shell({"chmod", "0644", temporary});
    c.shell({"chown", "0:0", temporary});
    c.shell({"mv", temporary, target});
    c.shell({"restorecon", target});
    const auto hash = sha256_file(source);
    need(c.shell({"sha256sum", target}).substr(0, 64) == hash, "published SELinux file differs");
    std::erase_if(installed, [&](const Installed &item) {
        return item.target == target;
    });
    installed.push_back({artifact, target, hash, {}, "0644", false});
}
} // namespace

void capture_emulator_selinux(Candidate &c, const Json &profile) {
    if (!layer_request(profile)) {
        return;
    }

    c.phase("selinux-emulator");
    const auto folder = layer_folder(c) / "emulator";
    ensure_private_directory(layer_folder(c));
    ensure_private_directory(folder);

    for (const auto &[name, path] : emulator_inputs) {
        (void)pull(c, path, folder / name);
    }
}

void prepare_odm_selinux_layer(Candidate &c, const Json &profile,
                               std::vector<Installed> &installed) {
    const auto *request = layer_request(profile);

    if (!request) {
        return;
    }

    c.phase("selinux-layer");
    const auto folder = layer_folder(c);
    const auto emulator = folder / "emulator";
    const auto machine = folder / "machine";
    const auto output = folder / "odm";
    ensure_private_directory(machine);
    ensure_private_directory(output);
    const auto &api_files = layout(profile);
    const auto &odm = api_files.odm;
    need(c.shell({"cat", "/vendor/etc/selinux/plat_sepolicy_vers.txt"}) == api_files.version,
         "machine policy version differs from the base API");

    for (const auto &path : api_files.pinned) {
        need(c.shell({"sha256sum", path}).substr(0, 64) ==
                     native_base_pin(profile.at("android"), "files", path),
             "pinned base compiler and init required: " + path);
    }

    std::vector<std::string> texts;
    Json pins = Json::object();
    unsigned index = 0;
    const auto read_machine = [&](const std::string &path) {
        const auto file = machine / std::to_string(index++);
        texts.push_back(pull(c, path, file));
        pins[path] = sha256_file(file);

        return texts.back();
    };
    std::vector<std::string> policy_texts;

    for (const auto &path : api_files.policies) {
        policy_texts.push_back(read_machine(path));
    }

    std::vector<std::string> file_texts, property_texts;

    for (const auto &path : api_files.file_contexts) {
        file_texts.push_back(read_machine(path));
    }

    // The layer replaces this file with its copy without the excluded keys.
    const auto vendor_files = read_machine(vendor_file_contexts);
    pins.erase(vendor_file_contexts);

    for (const auto &path : api_files.property_contexts) {
        property_texts.push_back(read_machine(path));
    }

    if (!api_files.odm_properties) {
        pins.erase(vendor_property_contexts);
    }

    const std::vector<std::string_view> policies(policy_texts.begin(), policy_texts.end());
    const auto voyemu = voyemu_parts(c, profile, *request);
    const auto additions = text(emulator / "policy", 16ULL << 20) + "\n" + voyemu.policy;
    const auto layer = odm_policy_layer(additions, policies,
                                        text(emulator / "public", 16ULL << 20));
    auto with_layer = policies;
    with_layer.push_back(layer.text);
    const auto vendor = machine_contexts_without(SelinuxContexts::file, vendor_files,
                                                 excluded_file_keys(*request));
    std::vector<std::string_view> files(file_texts.begin(), file_texts.end());
    files.push_back(vendor);
    const std::vector<std::string_view> properties(property_texts.begin(), property_texts.end());
    const auto odm_files =
            odm_contexts_layer(SelinuxContexts::file, text(emulator / "file_contexts", 4ULL << 20),
                               files, with_layer)
                    .text +
            voyemu_contexts(SelinuxContexts::file, voyemu.file_contexts, files, with_layer);
    const auto odm_properties = odm_contexts_layer(SelinuxContexts::property,
                                                   text(emulator / "property_contexts", 4ULL << 20),
                                                   properties, with_layer)
                                        .text +
                                voyemu_contexts(SelinuxContexts::property, voyemu.property_contexts,
                                                properties, with_layer);
    write(output / "odm_sepolicy.cil", layer.text);
    write(output / "odm_file_contexts", odm_files);
    write(output / "vendor_file_contexts", vendor);
    publish(c, output / "vendor_file_contexts", vendor_file_contexts, "selinux-layer-vendor-files",
            installed);
    publish(c, emulator / "signers", odm + "odm_mac_permissions.xml", "selinux-layer-signers",
            installed);

    for (const auto *name : {"odm_sepolicy.cil", "odm_file_contexts"}) {
        publish(c, output / name, odm + name, std::string("selinux-layer-") + name, installed);
    }

    if (api_files.odm_properties) {
        write(output / "odm_property_contexts", odm_properties);
        publish(c, output / "odm_property_contexts", odm + "odm_property_contexts",
                "selinux-layer-odm_property_contexts", installed);
    } else {
        write(output / "vendor_property_contexts", property_texts.back() + "\n" + odm_properties);
        publish(c, output / "vendor_property_contexts", vendor_property_contexts,
                "selinux-layer-vendor-properties", installed);
    }

    // The compiler of the pinned base system image, as init runs it.
    const auto version = c.shell({"cat", "/sys/fs/selinux/policyvers"});
    need(std::regex_match(version, std::regex("3[0-3]")),
         "supported kernel policy version required");
    const auto guest = "/data/local/tmp/voyemu-policy-" + c.token;
    c.shell({"mkdir", "-m", "0700", guest});
    std::vector<std::string> compile{"/system/bin/secilc",
                                     api_files.policies.front(),
                                     "-m",
                                     "-M",
                                     "true",
                                     "-G",
                                     "-N",
                                     "-c",
                                     version};
    compile.insert(compile.end(), api_files.policies.begin() + 1, api_files.policies.end());
    compile.insert(compile.end(), {odm + "odm_sepolicy.cil", "-o", guest + "/policy", "-f",
                                   "/sys/fs/selinux/null"});
    c.shell(compile, 120000);
    c.adbd({"pull", guest + "/policy", (output / "precompiled_sepolicy").string()});
    c.shell({"rm", "-r", guest});
    need(std::filesystem::file_size(output / "precompiled_sepolicy") > 0,
         "compiled policy required");

    for (const auto &[path, hash] : pins.items()) {
        need(c.shell({"sha256sum", path}).substr(0, 64) == hash.get<std::string>(),
             "machine policy input changed during compilation");
    }

    publish(c, output / "precompiled_sepolicy", odm + "precompiled_sepolicy",
            "compiled-selinux-policy", installed);

    for (const auto &[source, name] : api_files.identities) {
        (void)pull(c, source, output / name);
        publish(c, output / name, odm + name, "compiled-selinux-identity", installed);
    }

    Json outputs = Json::object();

    for (const auto &entry : std::filesystem::directory_iterator(output)) {
        outputs[entry.path().filename().string()] = sha256_file(entry.path());
    }

    write_private_json(
            folder / "receipt.json",
            {{"schema", 1},
             {"kernel_policy_version", std::stoul(version)},
             {"compiler_sha256", c.shell({"sha256sum", "/system/bin/secilc"}).substr(0, 64)},
             {"machine", pins},
             {"policy_statements", {{"kept", layer.kept}, {"dropped", layer.dropped}}},
             {"outputs", outputs}});
    c.events.push_back({{"phase", "selinux-layer"},
                        {"receipt_sha256", sha256_file(folder / "receipt.json")},
                        {"candidate_only", true}});
}

std::string machine_directory_label(const std::filesystem::path &root, const Json &profile,
                                    const std::string &path) {
    const auto originals = profile_originals_directory(root, profile.at("id").get<std::string>());
    const auto &install = profile.at("install");
    auto files = layout(profile).file_contexts;

    files.emplace_back(vendor_file_contexts);
    std::string contexts;

    for (const auto &guest : files) {
        const std::filesystem::path file(guest);
        const auto tree = std::find_if(install.begin(), install.end(), [&](const Json &entry) {
            return entry.value("type", std::string{}) == "tree" &&
                   entry.value("target", std::string{}) == file.parent_path().generic_string();
        });
        need(tree != install.end() &&
                     tree->at("artifact").get<std::string>().starts_with("original:"),
             "machine SELinux tree required: " + guest);
        const auto &original =
                profile.at("original").at(tree->at("artifact").get<std::string>().substr(9));
        const auto name = file.filename().string();
        const auto input = originals / original.at("file").get<std::string>() / name;
        need(sha256_file(input) == original.at("sha256").at(name).get<std::string>(),
             "machine file contexts differ: " + guest);
        contexts += text(input, 16ULL << 20);
    }

    return file_context_directory_label(contexts, path);
}

void relabel_selinux_layer(Candidate &c, const Json &profile) {
    if (!layer_request(profile)) {
        return;
    }

    c.phase("selinux-relabel");
    const auto &api_files = layout(profile);
    c.root_adbd();
    need(c.shell({"getenforce"}) == "Enforcing", "machine policy boot must be enforcing");

    if (api_files.remount) {
        c.writable();
    }

    std::string partitions;

    for (const auto &path : api_files.relabel) {
        partitions += " " + path;
    }

    // Only files whose label differs under the machine contexts change, which keeps the overlay
    // copies of unchanged system files out of the scratch partition.
    const auto changed = c.shell({"sh", "-c",
                                  "setenforce 0 && for p in" + partitions +
                                          "; do restorecon -R -v \"$p\"; done | grep -c . ; "
                                          "setenforce 1"},
                                 600000);
    need(c.shell({"getenforce"}) == "Enforcing", "relabel must restore enforcing mode");
    c.events.push_back({{"phase", "selinux-relabel"}, {"changed", trim(changed)}});
    c.reboot();
}

void android_candidate_permissive_root_steps(
        const std::function<std::string(const std::vector<std::string> &)> &shell,
        const std::function<void()> &steps) {
    std::string state;
    std::exception_ptr failure;
    std::string reason;

    try {
        shell({"setenforce", "0"});
        state = shell({"getenforce"});
    } catch (const std::exception &e) {
        reason = e.what();
    }

    if (state == "Permissive") {
        try {
            steps();
        } catch (const std::exception &e) {
            failure = std::current_exception();
            reason = e.what();
        }
    } else if (reason.empty()) {
        reason = "guest not Permissive for root steps: " + state;
    }

    std::string restored;

    try {
        shell({"setenforce", "1"});
        restored = shell({"getenforce"});
    } catch (const std::exception &e) {
        restored = e.what();
    }

    if (restored != "Enforcing") {
        throw VoyemuError("MACHINE_PREPARATION",
                          "guest Enforcing not restored after root steps: " + restored +
                                  (reason.empty() ? std::string{} : "; " + reason));
    }

    if (failure) {
        std::rethrow_exception(failure);
    }

    need(state == "Permissive", reason);
}

bool cold_selinux_file(const std::string &target) {
    return target.find("/etc/selinux/") != std::string::npos;
}

void read_cold_selinux_files(
        const std::map<std::string, std::string> &files, Json &checks,
        const std::function<std::string(const std::vector<std::string> &)> &shell) {
    need(shell({"getenforce"}) == "Enforcing", "machine policy cold boot must remain enforcing");
    // The machine policy lets neither su nor the stock shell read every policy file, such as the
    // MAC permissions and the hwservice contexts; only these reads run with the guest Permissive.
    android_candidate_permissive_root_steps(shell, [&] {
        for (const auto &[target, hash] : files) {
            record_cold_check(checks, "selinux:" + target,
                              shell({"sha256sum", target}).substr(0, 64), hash);
        }
    });
}

void verify_cold_selinux_files(Candidate &c, const Json &profile,
                               const std::vector<Installed> &installed, Json &checks) {
    std::map<std::string, std::string> files;
    const auto add = [&](const std::string &target, const std::string &hash) {
        need(files.emplace(target, hash).first->second == hash,
             "SELinux file recorded with two contents: " + target);
    };

    for (const auto &item : installed) {
        if (!item.mutable_seed && !item.sha256.empty() && cold_selinux_file(item.target)) {
            add(item.target, item.sha256);
        }
    }

    if (layer_request(profile)) {
        const auto receipt = read_private_json(layer_folder(c) / "receipt.json", 65536);
        const auto &odm = layout(profile).odm;

        for (const auto &[name, hash] : receipt.at("outputs").items()) {
            add(name == "vendor_file_contexts"       ? vendor_file_contexts
                : name == "vendor_property_contexts" ? vendor_property_contexts
                                                     : odm + name,
                hash.get<std::string>());
        }

        for (const auto &[path, hash] : receipt.at("machine").items()) {
            add(path, hash.get<std::string>());
        }
    }

    c.root_adbd();
    read_cold_selinux_files(files, checks, [&](const std::vector<std::string> &command) {
        return c.shell(command, android_candidate_cold_command_timeout(command));
    });
    c.events.push_back({{"phase", "selinux-files-cold-verified"},
                        {"enforcing", true},
                        {"files", files.size()}});
}
} // namespace voyemu::machine_preparation_detail

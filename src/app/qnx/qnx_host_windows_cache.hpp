#pragma once
#include "error.hpp"
#include "host_refresh.hpp"
#include "model.hpp"
#include "ordinary_path.hpp"
#include "os/path_encoding.hpp"
#include "owner_lock.hpp"
#include "qnx_host.hpp"
#include "qnx_host_internal.hpp"
#include "qnx_host_prebuilt.hpp"
#include "quickboot.hpp"
namespace voyemu {
// Installs the Windows engine of the published asset of prebuilt, a {url, sha256} pin, with the
// asset installer and checks its files against the verified runtime of component; an installed
// engine of the same recipe and asset is reused. The engine is host data, never part of a guest
// machine.
inline Json install_cached_windows_qnx_host(const std::filesystem::path &root,
                                            const Json &component, std::uint64_t reserve,
                                            const Json &prebuilt, bool offline,
                                            const InstallationLocks *held = nullptr) {
    const Check require{"QNX_HOST"};

    require(prebuilt.is_object() && sha256_text(prebuilt.value("sha256", std::string{})),
            "published Windows engine asset pin required");

    return install_qnx_bundle(root, component, prebuilt, "windows", offline, reserve, held);
}

// Never follow paths supplied by installed.json. Reconstruct the four bindings from
// the verified archive, the local worker and the pinned ANGLE members instead.
struct WindowsFactory {
    std::filesystem::path root, graphics;
    Json component, prebuilt, angle_pins;

    static WindowsFactory pinned(const std::filesystem::path &root);

    Json current(QnxToolSet &inputs) const {
        const Check need{"QNX_HOST"};
        const auto plan = qnx_host_files(root, component, "windows",
                                         prebuilt.at("sha256").get<std::string>());
        verify_qnx_installation(root, plan, inputs);
        const auto qemu = plan.engine / plan.binary;
        const auto angle = root / ".local/toolchains/native-sdk/emulator/lib64/gles_angle";
        const auto pins = qnx_factory_pins(plan, graphics, angle, ".dll", angle_pins, inputs);

        Json section{{"schema", 1},
                     {"qnx_qemu", path_utf8(qemu)},
                     {"graphics", path_utf8(graphics)},
                     {"angle", path_utf8(angle)},
                     {"pins", pins},
                     {"qnx_file_backend", plan.receipt.at("qnx_file_backend")}};
        need(qnx_host_managed_windows_bindings(section), "prepared Windows binding differs");

        return section;
    }

    // The six-key section is also used for explicit bindings. Its shape alone
    // never authorizes a refresh; require the independent factory proof.
    void proof(const Json &section, bool create, QnxToolSet &inputs) const {
        const Check need{"QNX_HOST"};
        const auto pin = sha256_bytes(section.dump());
        const auto target = pinned_asset_cache(root) / ("windows-factory-" + pin + ".json");
        const Json receipt{{"schema", 1},
                           {"kind", "windows-qnx-factory"},
                           {"section_sha256", pin},
                           {"archive_sha256", prebuilt.at("sha256")},
                           {"recipe_sha256", qnx_host_recipe_identity(component)}};
        const auto bytes = receipt.dump() + "\n";

        if (create) {
            publish_tool_bytes(root, target, bytes, sha256_bytes(bytes));
        }

        need(inputs.capture(target, ToolMode::private_data) == bytes.size() &&
                     read_qnx_host_binding_file(target).bytes == bytes,
             "unproven Windows factory binding");
    }

    Json view(const Json &shared) const {
        const Check need{"QNX_HOST"};
        need(shared.is_object() && shared.contains("windows") &&
                     qnx_host_managed_windows_bindings(shared.at("windows")),
             "unknown Windows binding");
        const auto &section = shared.at("windows");
        QnxToolSet inputs;
        proof(section, false, inputs);
        inputs.capture(qnx_host_bindings_path(root), ToolMode::private_data);
        need(current(inputs) == section, "Windows binding differs from local tools");

        return section;
    }

    Json prepare(QnxEngineMode mode, std::uint64_t reserve,
                 const InstallationLocks *held = nullptr) const {
        return prepare_checked(mode, reserve, [] {}, held);
    }

    template <class CheckPublication>
    Json prepare_checked(QnxEngineMode mode, std::uint64_t reserve,
                         CheckPublication check_publication,
                         const InstallationLocks *held = nullptr) const {
        const Check need{"QNX_HOST"};
        const auto file = qnx_host_bindings_path(root);
        const InstallationLocks lock(root,
                                     mode == QnxEngineMode::Installed
                                             ? InstallationLocks::Scope::installed
                                             : InstallationLocks::Scope::factory,
                                     held);
        const auto exists = std::filesystem::exists(std::filesystem::symlink_status(file));
        QnxHostBindingFile initial;
        QnxToolSet inputs;

        if (exists) {
            const auto stamp = checked_tool_stamp(file, ToolMode::private_data);
            initial = read_qnx_host_binding_file(file);
            need(checked_tool_stamp(file, ToolMode::private_data) == stamp,
                 "Windows binding changed");
            need(initial.document.is_object() && initial.document.contains("windows") &&
                         qnx_host_managed_windows_bindings(initial.document.at("windows")),
                 "unknown Windows binding");
            proof(initial.document.at("windows"), false, inputs);
        }

        if (mode != QnxEngineMode::Installed) {
            install_cached_windows_qnx_host(root, component, reserve, prebuilt,
                                            mode == QnxEngineMode::Offline, &lock);
        }

        const auto section = current(inputs);
        lock.verify();

        if (!exists) {
            proof(section, true, inputs);
            inputs.verify();
            lock.before_publish();
            const auto bytes = Json{{"schema", 1}, {"windows", section}}.dump() + "\n";
            publish_tool_bytes(root, file, bytes, sha256_bytes(bytes), &lock);

            return view(read_qnx_host_binding_file(file).document);
        }

        auto updated = initial.document;
        updated["windows"] = section;
        need(cache_file_identity(file) == initial.identity && sha256_file(file) == initial.pin,
             "Windows binding changed");

        if (updated == initial.document) {
            return section;
        }

        const auto saved = file.parent_path() / ("portable-host-" + initial.pin + ".previous.json");
        inputs.verify();
        lock.before_publish();
        publish_tool_bytes(root, saved, initial.bytes, initial.pin, &lock);
        inputs.capture(saved, ToolMode::private_data);
        proof(section, true, inputs);
        auto identity = initial.identity;
        const auto read = [&](const auto &path) {
            const auto state = read_qnx_host_binding_file(path);
            need(state.identity == identity, "Windows factory file replaced");

            return state.bytes;
        };
        const auto write = [&](const auto &path, const auto &bytes) {
            write_private_json_bytes(path, bytes, 128 * 1024);
            identity = cache_file_identity(path);
        };
        publish_host_refresh(
                std::array<HostRefreshRecord, 3>{
                        {{file, initial.bytes, updated.dump() + "\n"}, {}, {}}},
                read, write, [&] {
                    need(view(updated) == section, "Windows factory inputs changed");
                    check_publication();
                    inputs.verify();
                    lock.verify();
                });

        return section;
    }
};
} // namespace voyemu

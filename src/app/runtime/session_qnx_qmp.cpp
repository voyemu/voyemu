#include "error.hpp"
#include "os/path_encoding.hpp"
#include "session_internal.hpp"

// The QMP command channel of the owned QNX engine on every host: continuing the paused engine,
// with or without a checkpoint, and pausing it for persistence. session_posix.cpp and
// session_windows.cpp only connect to the endpoint and check that it belongs to the engine.
namespace voyemu {
using namespace session_detail;

bool Session::continue_qnx_guest() {
    if (qmp_cont_rejected_generation_ == cluster_generation_) {
        throw VoyemuError("QMP_CONT", "cont rejected");
    }

    const bool observing = qmp_cont_unknown_generation_ == cluster_generation_;
    // No guest instruction runs until the shutdown cause stream of the generation is subscribed.
    std::function<void()> verify_owner;
    auto stream = connect_qnx_shutdown_monitor() ? connect_qnx_qmp(verify_owner) : nullptr;

    if (!stream) {
        if (observing) {
            throw VoyemuError("QMP_CONT_UNKNOWN", "owned QMP unavailable");
        }

        return false;
    }

    QmpClient qmp(std::move(stream), verify_owner);
    const auto restore_boot_roms = [this](const std::string &roms) {
        restore_qnx_checkpoint_boot_roms(
                qnx_checkpoint_,
                path_from_utf8(expand_session_path(cluster_spec_.at("ram").get<std::string>(),
                                                   directory_, session_id_)),
                roms);
    };

    // A cont reply and a later observation of running are distinct evidence. Neither
    // proves that the guest has executed its loader or produced a frame.
    const auto record_cont = [this](const char *result) {
        auto &receipt = deliveries_["qnx"]["qmp_cont"];
        receipt = {{"generation", cluster_generation_}, {"result", result}};
        logging::try_write(logging::Level::info, "qnx", "qmp.cont", receipt);
    };

    if (observing) {
        // Even a paused observation cannot disprove delivery on the previous connection.
        const auto status = qmp.query("query-status", nullptr, "QMP_CONT_UNKNOWN");
        qmp.verify_owner();

        if (!status.contains("running") || !status.at("running").is_boolean() ||
            !status.at("running").get<bool>() || !status.contains("status") ||
            status.at("status") != "running") {
            throw VoyemuError("QMP_CONT_UNKNOWN", "running not verified");
        }
    } else {
        try {
            if (!qnx_qmp_continue(qmp, qnx_checkpoint_, restore_boot_roms)) {
                return false;
            }
        } catch (const VoyemuError &error) {
            if (error.code() == "QMP_CONT_UNKNOWN") {
                qmp_cont_unknown_generation_ = cluster_generation_;
                record_cont("unknown");
            } else if (error.code() == "QMP_CONT") {
                qmp_cont_rejected_generation_ = cluster_generation_;
                record_cont("rejected");
            }

            throw;
        }
    }

    qmp_cont_ = true;
    record_cont(observing ? "running_observed" : "acknowledged");

    if (qnx_checkpoint_.resume) {
        logging::write(logging::Level::info, "qnx", "checkpoint.vm_ready",
                       {{"host_elapsed_ms", std::chrono::duration<double, std::milli>(
                                                    std::chrono::steady_clock::now() - qnx_started_)
                                                    .count()}});
    }

    return true;
}

void Session::set_qnx_persistence_paused(bool paused) {
    if (!qnx_.alive()) {
        throw VoyemuError("QNX_PERSISTENCE", "owned QEMU unavailable");
    }

    std::function<void()> verify_owner;
    auto stream = connect_qnx_qmp(verify_owner);

    if (!stream) {
        throw VoyemuError("QMP_OWNER", "owned QEMU does not serve its QMP endpoint");
    }

    QmpClient qmp(std::move(stream), verify_owner);

    // A stop whose reply is lost may already have paused the engine.
    if (paused) {
        qnx_persistence_paused_ = true;
    }

    qnx_qmp_set_paused(qmp, paused);
    qnx_persistence_paused_ = paused;
}
} // namespace voyemu

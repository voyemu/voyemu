#pragma once
#include "model.hpp"
#include "qnx_checkpoint.hpp"
#include <functional>
#include <memory>
#include <string>
#include <string_view>

// The QMP conversation with an owned engine, shared by all hosts. Only the line stream, a
// Unix-domain socket on macOS and Linux and loopback TCP on Windows, and the check that its
// endpoint still belongs to the owned engine come from the host backend.
namespace voyemu::session_detail {
// A line channel to a QMP endpoint; qmp_connect and the QNX endpoint of the session open it.
// Failures are IPC_* codes.
class QmpStream {
public:
    virtual ~QmpStream() = default;
    virtual void write(const std::string &text, int timeout_ms) = 0;
    virtual std::string read_line(int timeout_ms) = 0;
};

// One QMP command conversation: the greeting, capability negotiation, then commands matched to
// their replies by id. The owner check, when set, runs after the connection, after the greeting and
// before every command that changes the engine.
class QmpClient {
public:
    // The replies a command may be preceded by: events and replies to other ids.
    static constexpr unsigned reply_bound = 8;
    static constexpr int read_timeout_ms = 300;

    // Throws QMP_GREETING for a server without a QMP greeting and QMP_CAPABILITIES when the
    // negotiation is rejected or unanswered.
    QmpClient(std::unique_ptr<QmpStream> stream, std::function<void()> owner = {});

    // The "return" of a command that leaves the engine unchanged. An error, malformed or missing
    // reply throws code.
    Json query(std::string_view command, const Json &arguments, const std::string &code);
    // The "return" of a command that changes the engine. An error reply throws code; a malformed
    // or missing reply leaves the change unknown and throws code_UNKNOWN.
    Json change(std::string_view command, const Json &arguments, const std::string &code);
    void verify_owner() const;

private:
    Json exchange(std::string_view command, const Json &arguments, const std::string &code,
                  const std::string &missing);
    Json read_reply(std::string_view command, const std::string &id, const std::string &missing);

    std::unique_ptr<QmpStream> stream_;
    std::function<void()> verify_owner_;
    unsigned sequence_ = 0;
};

// Continues the QNX engine that started paused by -S. With a checkpoint it first reads the
// incoming migration: a shared-RAM checkpoint whose incoming migration has not started repairs
// the boot ROMs through restore_boot_roms, which receives the "info roms" text, starts the
// cpr-reboot incoming migration and returns false; a migration still in progress returns false.
// QNX_CHECKPOINT reports a failed checkpoint query, QNX_CACHE_RAM a shared-RAM engine that is not
// paused for incoming, QMP_CONT a rejected cont.
bool qnx_qmp_continue(QmpClient &qmp, const QnxCheckpoint &checkpoint,
                      const std::function<void(const std::string &roms)> &restore_boot_roms);
// Stops or continues the QNX engine for a persistence flush and verifies the boolean run state
// that query-status reports; every failure is QNX_PERSISTENCE.
void qnx_qmp_set_paused(QmpClient &qmp, bool paused);
} // namespace voyemu::session_detail

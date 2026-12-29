#pragma once
#include "model.hpp"
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <string_view>
namespace voyemu::logging {
enum class Level {
    debug,
    info,
    error
};
Json record(Level, std::string_view component, std::string_view message,
            Json fields = Json::object());
// Ordinary commands: write() shows no record on the console unless verbose() asks for it.
void human_console(bool enabled);
// On a human console, write() also prints info and error records, and debug records with
// VOYEMU_LOG_LEVEL=debug, as "component: message; key=value".
void verbose(bool enabled);
// Gate expensive diagnostics on an explicit debug level.
bool debug_enabled();
// Creates a new private command log using the local start time and a suffix when the name is
// taken. Writes keep all JSON records, including debug. Keeps the newest 20 log files and returns
// the selected path, or an empty path when the file cannot be created.
std::filesystem::path open_file(const std::filesystem::path &directory, std::string_view command);
std::filesystem::path open_file(const std::filesystem::path &directory, std::string_view command,
                                std::chrono::system_clock::time_point started);
// The terminal columns of UTF-8 text: CJK ideographs and fullwidth forms take two columns.
std::size_t terminal_columns(std::string_view text);
// Writes one console line to stderr. A live line is replaced in place by the next console line or
// ended by the next log line; empty text only ends a live line.
void console_line(std::string_view text, bool live);
// Writes an empty console line, after ending a live line.
void console_blank();
void write(Level, std::string_view component, std::string_view message,
           Json fields = Json::object());
// Keep the classified failure, never the exception text, in command and supervisor diagnostics.
std::string diagnostic_code(const std::exception_ptr &failure);
void command_failed(const std::exception_ptr &failure);
// write() for destructors and cleanup paths: a record that cannot be written is dropped, never
// thrown.
void try_write(Level, std::string_view component, std::string_view message,
               Json fields = Json::object()) noexcept;
// try_write() with the one field key=value built inside it, for destructors, where building Json
// fields at the call site could throw.
void try_write(Level, std::string_view component, std::string_view message, std::string_view key,
               const char *value) noexcept;
} // namespace voyemu::logging

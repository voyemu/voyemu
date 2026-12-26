#pragma once
#include "session_internal.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <aclapi.h>

#include "wine_native_backend_windows.hpp"

// Named pipe and file owner helpers of the Windows parts of Session.
namespace voyemu::session_detail {
std::wstring pipe_name(const std::filesystem::path &endpoint);
bool owned_windows_file(HANDLE file);
} // namespace voyemu::session_detail

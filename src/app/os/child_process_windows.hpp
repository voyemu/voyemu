#pragma once
#include "core/process.hpp"

namespace voyemu::os {
std::wstring child_command_line(const ProcessSpec &spec);
std::vector<wchar_t> child_environment(const ProcessSpec &spec, const wchar_t *inherited);
} // namespace voyemu::os

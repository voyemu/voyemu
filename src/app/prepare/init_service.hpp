#pragma once
#include <string>
#include <string_view>
namespace voyemu {
// Removes the init service name from the text of an init .rc file: the service section that
// declares it up to the next section keyword, as init reads it, and every "start name" command.
// Fails with INIT_SERVICE unless the text declares the service exactly once and starts it, so a
// removal never passes silently on a file that changed.
std::string remove_init_service(std::string_view text, std::string_view name);
} // namespace voyemu

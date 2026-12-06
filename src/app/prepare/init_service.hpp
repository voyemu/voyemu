#pragma once
#include <string>
#include <string_view>
namespace voyemu {
// Keeps only what init needs to run the service name of an init .rc file: each action trigger
// that starts it with that start command, and the service section with its options. The other
// commands of those actions stay out: they belong to other services or to vehicle hardware, such
// as a kernel module the emulator kernel cannot load. Fails with INIT_SERVICE unless the text
// declares the service exactly once and starts it.
std::string carry_init_service(std::string_view text, std::string_view name);
} // namespace voyemu

#pragma once
#include <cstdint>

namespace voyemu::os {
// Only a supervisor-local, still open launch channel can vouch for this relationship.
bool owned_session_child(std::int64_t owner, std::int64_t child);
} // namespace voyemu::os

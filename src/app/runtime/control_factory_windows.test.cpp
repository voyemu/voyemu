#include "host_payload.hpp"
#include "qnx_host_windows_cache.hpp"

namespace voyemu {
// Only the control latency test launcher substitutes the factory inputs.
WindowsFactory WindowsFactory::pinned(const std::filesystem::path &root) {
    const auto catalog = read_private_json(root / "control-catalog.json");

    return {root, host_program(root), catalog.at("component"), catalog.at("archive"),
            catalog.at("angle")};
}
} // namespace voyemu

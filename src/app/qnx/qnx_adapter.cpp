#include "qnx_adapter.hpp"

namespace voyemu {
namespace {
#include "qnx_adapter_registry.inc"

// Each element sits at the index that its adapter names.
constexpr bool indexed() {
    for (std::size_t index = 0; index < qnx_adapter_registry_data.size(); ++index) {
        if (static_cast<std::size_t>(qnx_adapter_registry_data[index].adapter) != index) {
            return false;
        }
    }

    return true;
}

static_assert(indexed());
} // namespace

const std::span<const QnxAdapterSpec> qnx_adapter_registry{qnx_adapter_registry_data};
} // namespace voyemu

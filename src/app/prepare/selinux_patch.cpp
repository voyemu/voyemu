#include "selinux_patch.hpp"
#include "error.hpp"
#include "process.hpp"
#include <array>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
namespace voyemu {
std::string apply_selinux_context_patch(std::string_view id, unsigned api, std::string_view input) {
    if (api == 30 && id == "selinux-hash-api30") {
        constexpr std::string_view pin =
                "f1e41e034fbb8e72dbafd180f86188cee6e04facde570982f199160079bfe04f";

        if (sha256_bytes(input) != pin) {
            throw VoyemuError("SELINUX_PATCH_MISMATCH",
                              "exact patched API30 CIL followed by mapping required");
        }

        return std::string(pin) + "\n";
    }

    if (api == 30 && (id == "selinux-services-api30" || id == "selinux-service-contexts-api30")) {
        const bool policy = id == "selinux-services-api30";
        const std::string_view input_pin =
                policy ? "f6d5316e443b6830d5331e6586cc0fc1df2ea8a59853ae3b0870945990145a17"
                       : "e4a9f3406dc9c3ff5a03c4b478941e02bede17ee95798bdbce1a31cc33f40959";

        if (sha256_bytes(input) != input_pin) {
            throw VoyemuError("SELINUX_PATCH_MISMATCH",
                              "exact API30 platform service policy/context required");
        }

        const std::string_view addition =
                policy ? R"RULES(
; voyemu API30 cockpit services
(type voyemu_cockpit_service)
(roletype object_r voyemu_cockpit_service)
(typeattributeset service_manager_type (voyemu_cockpit_service))
(allow system_app voyemu_cockpit_service (service_manager (add find)))
)RULES"
                       : R"CONTEXTS(qg.canbus u:object_r:voyemu_cockpit_service:s0
qg.setting u:object_r:voyemu_cockpit_service:s0
qg.display_manager u:object_r:voyemu_cockpit_service:s0
multidisplay u:object_r:voyemu_cockpit_service:s0
multiwindow u:object_r:voyemu_cockpit_service:s0
)CONTEXTS";
        const auto output = std::string(input) + std::string(addition);
        const std::string_view output_pin =
                policy ? "ff445a22bb8718bed947ca97f05d091d0e62a87bb309165cc2c67945e7bd2d14"
                       : "ac366650a5d9e011d299845155d1319a1f35ec92e107cc1cded0973fa945f1b5";

        if (sha256_bytes(output) != output_pin) {
            throw VoyemuError("SELINUX_PATCH_MISMATCH", "API30 service output differs");
        }

        return output;
    }

    throw VoyemuError("SELINUX_PATCH_NOT_FOUND", "unsupported context recipe");
}
} // namespace voyemu

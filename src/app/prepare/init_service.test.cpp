#include "init_service.hpp"
#include "error.hpp"
#include <iostream>
#include <stdexcept>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

static bool rejected(std::string_view text, std::string_view name) {
    try {
        (void)carry_init_service(text, name);
    } catch (const VoyemuError &error) {
        return std::string_view(error.what()).starts_with("INIT_SERVICE:");
    }

    return false;
}

int main() {
    try {
        // Carrying a service keeps each trigger that starts it with only that start command, then
        // the service section with its options across blank and comment lines; the module load
        // and the other services of the same action stay out.
        const std::string vehicle = "import /vendor/etc/init/hw/init.other.rc\n"
                                    "on boot\n"
                                    "    insmod /vendor/lib/modules/ethernet.ko\n"
                                    "    start telnet\n"
                                    "    start other\n"
                                    "\n"
                                    "on property:sys.ready=1\n"
                                    "    write /proc/ready 1\n"
                                    "\n"
                                    "service other /vendor/bin/other\n"
                                    "    class main\n"
                                    "\n"
                                    "service telnet /system/bin/sh /vendor/etc/telnet.sh\n"
                                    "    class main\n"
                                    "    # root shell\n"
                                    "\n"
                                    "    user root\n"
                                    "    disabled\n"
                                    "    seclabel u:r:shell:s0\n"
                                    "on charger\n"
                                    "    start telnet\n";
        check(carry_init_service(vehicle, "telnet") ==
                      "on boot\n"
                      "    start telnet\n"
                      "\n"
                      "on charger\n"
                      "    start telnet\n"
                      "\n"
                      "service telnet /system/bin/sh /vendor/etc/telnet.sh\n"
                      "    class main\n"
                      "    user root\n"
                      "    disabled\n"
                      "    seclabel u:r:shell:s0\n",
              "carried service with its start triggers only");
        // A missing, a duplicate or a never started service, a name prefix, an invalid name and
        // CRLF text fail instead of carrying something else.
        check(rejected("on boot\n    start telnet\n", "telnet"), "missing service rejected");
        check(rejected(vehicle + "service telnet /system/bin/sh\n", "telnet"),
              "duplicate service rejected");
        check(rejected("service telnet /system/bin/sh\n    oneshot\n", "telnet"),
              "never started service rejected");
        check(rejected(vehicle, "teln"), "name prefix rejected");
        check(rejected(vehicle, "tel net"), "invalid name rejected");
        check(rejected("service telnet /system/bin/sh\r\non boot\r\n    start telnet\r\n",
                       "telnet"),
              "CRLF text rejected");
        std::cout << "init service carry exact and fail-closed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

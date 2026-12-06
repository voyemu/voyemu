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
        (void)remove_init_service(text, name);
    } catch (const VoyemuError &error) {
        return std::string_view(error.what()).starts_with("INIT_SERVICE:");
    }

    return false;
}

static bool carry_rejected(std::string_view text, std::string_view name) {
    try {
        (void)carry_init_service(text, name);
    } catch (const VoyemuError &error) {
        return std::string_view(error.what()).starts_with("INIT_SERVICE:");
    }

    return false;
}

static void carry_checks() {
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
    check(carry_rejected("on boot\n    start telnet\n", "telnet"), "missing service rejected");
    check(carry_rejected(vehicle + "service telnet /system/bin/sh\n", "telnet"),
          "duplicate service rejected");
    check(carry_rejected("service telnet /system/bin/sh\n    oneshot\n", "telnet"),
          "never started service rejected");
    check(carry_rejected(vehicle, "teln"), "name prefix rejected");
    check(carry_rejected(vehicle, "tel net"), "invalid name rejected");
    check(carry_rejected("service telnet /system/bin/sh\r\non boot\r\n    start telnet\r\n",
                         "telnet"),
          "CRLF text rejected");
}

int main() {
    try {
        const std::string text = "on early-init\n"
                                 "    start ueventd\n"
                                 "    start watch\n"
                                 "\n"
                                 "on init\n"
                                 "    sysclktz 0\n"
                                 "\n"
                                 "service watch /sbin/watch\n"
                                 "    class core\n"
                                 "    critical\n"
                                 "    seclabel u:r:watch:s0\n"
                                 "    oneshot\n"
                                 "\n"
                                 "service watcher /system/bin/watcher\n"
                                 "    class main\n"
                                 "\n"
                                 "on boot\n"
                                 "    start watcher\n"
                                 "    start watch\n";
        // Only the service section and its start commands go; the neighbors stay byte for byte.
        check(remove_init_service(text, "watch") == "on early-init\n"
                                                    "    start ueventd\n"
                                                    "\n"
                                                    "on init\n"
                                                    "    sysclktz 0\n"
                                                    "\n"
                                                    "\n"
                                                    "service watcher /system/bin/watcher\n"
                                                    "    class main\n"
                                                    "\n"
                                                    "on boot\n"
                                                    "    start watcher\n",
              "service section and start commands removed exactly");
        // A section that ends at the next section without a blank line keeps that section.
        check(remove_init_service("service watch /sbin/watch\n    critical\non boot\n    start "
                                  "watch\n    start other\n",
                                  "watch") == "on boot\n    start other\n",
              "service section ends at the next section");
        // Init reads options across blank and comment lines and regardless of indentation until
        // the next section keyword, so they go too; the blank line before that section stays.
        check(remove_init_service("on init\n    sysclktz 0\nservice watch /sbin/watch\n    class "
                                  "core\n\n    # quiet\n    user root\noneshot\n\n# boot\non "
                                  "boot\n    start watch\n",
                                  "watch") == "on init\n    sysclktz 0\n\n# boot\non boot\n",
              "service options after blank and comment lines removed");
        // A missing, a duplicate or a never started service, a name prefix and an invalid name
        // fail instead of returning the text unchanged.
        check(rejected("on boot\n    start watch\n", "watch"), "missing service rejected");
        check(rejected(text + "service watch /sbin/watch\n    oneshot\n", "watch"),
              "duplicate service rejected");
        check(rejected("service watch /sbin/watch\n    oneshot\n", "watch"),
              "never started service rejected");
        check(rejected(text, "watc"), "name prefix rejected");
        check(rejected(text, "wat ch"), "invalid name rejected");
        check(rejected("service watch /sbin/watch\r\non boot\r\n    start watch\r\n", "watch"),
              "CRLF text rejected");
        carry_checks();
        std::cout << "init service removal and carry exact and fail-closed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

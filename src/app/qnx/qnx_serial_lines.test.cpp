#include "qnx_serial_lines.hpp"
#include "os/platform.hpp"
#include "scratch_directory.hpp"
#include <iostream>
#include <stdexcept>
using namespace voyemu;
namespace {
void check(bool value, const char *why) {
    if (!value) {
        throw std::runtime_error(why);
    }
}

void append(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::app);

    output << bytes;
    check(output.good(), "fixture write");
}
} // namespace

int main() {
    try {
        ScratchDirectory scratch("qnx-serial-lines");
        const auto &directory = scratch.path();
        const auto serial = directory / "qnx-serial.log";
        QnxSerialLines lines;

        check(lines.read(serial).empty(), "missing file has no lines");
        append(serial, "QMC BEGIN raw-OEM-QNX6-readonly\r\nQIP STARTUP ignition reason=gauge-ch");
        check(lines.read(serial) == "QMC BEGIN raw-OEM-QNX6-readonly\n", "complete line only");
        append(serial,
               "eck\nNov 15 20:00:00.123    ssplash  qm  12 QMC CHILD begin=animation-ready\n" +
                       std::string(300, 'x') + "\nQIP GAUGE window-ready=/dev/screen/7\n");
        check(lines.read(serial) ==
                      "QIP STARTUP ignition reason=gauge-check\nQMC CHILD begin=animation-ready\n"
                      "QIP GAUGE window-ready=/dev/screen/7\n",
              "partial line joined, slog2 header removed, overlong line dropped");
        check(lines.read(serial).empty(), "each line once");

        // A new QEMU incarnation truncates the file and is read from its start.
        std::filesystem::remove(serial);
        append(serial, "QMC BEGIN\n");
        check(lines.read(serial) == "QMC BEGIN\n", "new incarnation from its start");

        const auto boot = directory / "boot.log";
        QnxSerialLines loader;
        loader.watch_loader(boot);
        append(boot, "[tid=1]init_loader_and_launcher:1576 Couldn't attach to irq=297 : error = "
                     "Invalid argument\r\nIFS2 loading failed\n"
                     "[tid=1]init_loader_and_launcher:1745 IFS2 loading failed later\n"
                     "[tid=1]init_loader_and_launcher:1745 IFS2 loading failed\r");
        loader.read(boot);
        check(!loader.loader_failed(), "IRQ, unrelated text or partial failure aborted boot");
        append(boot, "\n/proc/boot/bin/devb-ram\n");
        loader.read(boot);
        check(loader.loader_failed(), "terminal loader failure missed while QEMU stayed alive");
        loader = {};
        loader.watch_loader(boot);
        loader.read(boot);
        check(!loader.loader_failed(), "previous generation aborted fresh boot");

        // Creating a symbolic link needs a privilege on Windows.
        if (!voyemu::os::host_windows) {
            // A symbolic link is not the session UART file.
            const auto other = directory / "other.log";
            append(other, "QIP STARTUP ignition reason=gauge-check\n");
            std::filesystem::remove(serial);
            std::filesystem::create_symlink(other, serial);
            QnxSerialLines fresh;
            check(fresh.read(serial).empty(), "symbolic link rejected");
        }

        scratch.cleanup();
        std::cout << "QNX serial lines: framing, slog2, bounds, incarnation, link PASS\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';

        return 1;
    }
}

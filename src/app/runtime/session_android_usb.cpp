#include "android_usb_drive.hpp"
#include "os/path_encoding.hpp"
#include "session_internal.hpp"
#include "usb_drive_image.hpp"
#include "usb_drive_qmp.hpp"

// The USB drive of the multimedia guest: QMP hotplug of the usb-storage device and the guest
// volume that vold mounts from it.
namespace voyemu {
using namespace session_detail;
namespace {
using usb::Clock;
using usb::remaining_ms;
} // namespace

Json Session::usb_drive(std::optional<bool> attached) {
    if (android_spec_.empty()) {
        throw VoyemuError("TEST_UNSUPPORTED", "no prepared multimedia");
    }

    if (stopped_ || test_services_closed_ || !android_powered_ || android_qmp_.is_null()) {
        throw VoyemuError("USB_DRIVE", "multimedia is not running");
    }

    const auto changed = plug_usb_drive(attached);

    return {{"attached", usb_port_ == UsbPort::attached},
            {"changed", changed},
            {"android_generation", android_generation_}};
}

bool Session::plug_usb_drive(std::optional<bool> attached) {
    const auto settled = [&] {
        return usb_port_ == UsbPort::attached || usb_port_ == UsbPort::detached;
    };

    if (settled() && (!attached || *attached == (usb_port_ == UsbPort::attached))) {
        return false;
    }

    const auto image = path_from_utf8(android_spec_.at("machine").get<std::string>()) /
                       "usb-drive.img";

    // Prepare the first test image outside the QMP budget. Never replace a possibly open image.
    if (usb_port_ == UsbPort::detached && !std::filesystem::exists(image)) {
        usb_drive::write_test_drive(image);
    }

    const auto deadline = Clock::now() + std::chrono::seconds(10);
    std::optional<usb::UsbDriveQmp> channel;
    try {
        channel.emplace(qmp_connect(android_qmp_, remaining_ms(deadline)), deadline);
    } catch (const std::exception &error) {
        throw VoyemuError(settled() ? "USB_DRIVE" : "USB_DRIVE_UNKNOWN",
                          "QMP channel unavailable: " + std::string(error.what()));
    }

    auto &delivery = deliveries_["android"]["usb_drive"]["attached"];
    bool changed;
    try {
        changed = channel->apply(usb_port_, attached, image, deadline);
    } catch (const VoyemuError &) {
        delivery = settled() ? Json(usb_port_ == UsbPort::attached) : Json(nullptr);
        throw;
    }

    delivery = usb_port_ == UsbPort::attached;

    if (changed) {
        logging::write(logging::Level::info, "android",
                       usb_port_ == UsbPort::attached ? "usb.attached" : "usb.detached",
                       {{"generation", android_generation_}});
    }

    return changed;
}

bool Session::release_usb_drive() {
    try {
        plug_usb_drive(false);

        return usb_port_ == UsbPort::detached;
    } catch (const std::exception &error) {
        logging::write(logging::Level::error, "android", "usb.release_failed",
                       {{"error", error.what()}});

        return false;
    }
}

std::optional<std::string> Session::usb_drive_volume_state(Clock::time_point deadline) {
    if (!android_transport_ready_ || Clock::now() >= deadline) {
        return std::nullopt;
    }

    const auto listed = adb({"shell", "sm", "list-volumes", "public"},
                            std::min(5000, remaining_ms(deadline)));

    if (!listed.timed_out && !listed.exit_code) {
        if (const auto state = usb_volume_state(listed.output, usb_drive_volume_uuid)) {
            return state;
        }
    }

    if (Clock::now() >= deadline) {
        return std::nullopt;
    }

    const auto mounts = adb({"shell", "cat", "/proc/mounts"},
                            std::min(5000, remaining_ms(deadline)));

    if (mounts.timed_out || mounts.exit_code) {
        return std::nullopt;
    }

    return usb_volume_mount_state(mounts.output, usb_drive_volume_uuid);
}
} // namespace voyemu

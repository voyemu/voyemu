#pragma once
#include "android_usb_drive.hpp"
#include "qmp_client.hpp"
#include <algorithm>
#include <chrono>
#include <set>

namespace voyemu::session_detail::usb {
using Clock = std::chrono::steady_clock;

inline int remaining_ms(Clock::time_point deadline) {
    return static_cast<int>(std::max<std::int64_t>(
            1, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now())
                       .count()));
}

class UsbDriveQmp {
public:
    UsbDriveQmp(std::unique_ptr<QmpStream> stream, Clock::time_point deadline)
        : stream_(std::move(stream)) {
        const auto greeting = read(deadline);

        require(greeting.size() == 1 && greeting.contains("QMP"));
        const auto &qmp = greeting.at("QMP");
        require(qmp.contains("capabilities") && qmp.at("capabilities").is_array() &&
                qmp.contains("version") && qmp.at("version").contains("qemu") &&
                qmp.at("version").contains("package") &&
                qmp.at("version").at("package").is_string());

        for (const auto &capability : qmp.at("capabilities")) {
            require(capability.is_string());
        }

        const auto &version = qmp.at("version").at("qemu");

        for (const auto *part : {"major", "minor", "micro"}) {
            require(version.contains(part) && version.at(part).is_number_unsigned());
        }

        execute("qmp_capabilities", nullptr, deadline);
    }

    // Only a well-formed rejection proves that a change did not happen. This private
    // stream has one outstanding command, no request ids and no out-of-band execution.
    Json execute(const std::string &command, const Json &arguments, Clock::time_point deadline) {
        Json message{{"execute", command}};

        if (!arguments.is_null()) {
            message["arguments"] = arguments;
        }

        deleted_ = false;
        const auto line = message.dump() + "\n";
        check_deadline(deadline);
        stream_->write(line, remaining_ms(deadline));

        for (;;) {
            auto reply = read(deadline);

            if (reply.contains("event")) {
                observe(reply);
                continue;
            }

            require(reply.size() == 1 && (reply.contains("return") || reply.contains("error")));

            if (reply.contains("error")) {
                const auto &error = reply.at("error");
                require(text(error, "class") && error.contains("desc") &&
                        error.at("desc").is_string());
                throw VoyemuError("USB_DRIVE",
                                  command + " rejected: " + error.at("desc").get<std::string>());
            }

            auto &result = reply.at("return");

            if (command == "human-monitor-command") {
                require(result.is_string());
            } else if (command == "qom-list" || command == "query-block") {
                require(result.is_array());
            } else {
                require(result.is_object() && result.empty());
            }

            return std::move(result);
        }
    }

    // Keep the last dispatched phase across reconnects. Never adopt a pre-existing
    // block or device, even one with exactly the expected name and image.
    bool apply(UsbPort &port, std::optional<bool> target, const std::filesystem::path &image,
               Clock::time_point deadline) {
        try {
            if (port != UsbPort::attached) {
                if (port == UsbPort::detached) {
                    port = UsbPort::checking;
                }

                const auto observed = inspect(image, deadline);

                // A pending removal may still complete; it cannot prove attachment.
                if ((port == UsbPort::checking && observed != UsbPort::detached) ||
                    (observed == UsbPort::attached && port != UsbPort::attaching)) {
                    throw VoyemuError("USB_DRIVE_UNKNOWN", "USB port busy or removal pending");
                }

                port = observed;
            }

            if (!target) {
                return false; // Explicit UI observation: no mutation.
            }

            if (*target) {
                if (port == UsbPort::attached) {
                    return false;
                }

                if (port == UsbPort::detached) {
                    open_backend(port, image, deadline);
                }

                port = UsbPort::attaching;
                try {
                    execute("device_add", usb_drive_device_arguments(), deadline);
                } catch (const VoyemuError &error) {
                    if (error.code() == "USB_DRIVE") {
                        port = UsbPort::backend;
                        const auto observed = inspect(image, deadline);
                        require(observed != UsbPort::attached);

                        if (observed == UsbPort::backend) {
                            release_backend(image, deadline);
                        }

                        port = UsbPort::detached;
                    }

                    throw;
                }

                port = UsbPort::attached;

                return true;
            }

            if (port == UsbPort::backend) {
                release_backend(image, deadline);
                port = UsbPort::detached;

                return false; // No device was unplugged.
            }

            if (port == UsbPort::detached) {
                return false;
            }

            port = UsbPort::detaching;
            try {
                detach(image, deadline);
            } catch (const VoyemuError &error) {
                if (error.code() == "USB_DRIVE") {
                    port = UsbPort::attached;
                }

                throw;
            }

            port = UsbPort::detached;

            return true;
        } catch (const VoyemuError &error) {
            if (error.code() == "USB_DRIVE_UNKNOWN" ||
                (error.code() == "USB_DRIVE" &&
                 (port == UsbPort::detached || port == UsbPort::attached))) {
                throw;
            }

            throw VoyemuError("USB_DRIVE_UNKNOWN", error.what());
        }
    }

private:
    void open_backend(UsbPort &port, const std::filesystem::path &image,
                      Clock::time_point deadline) {
        const auto command = usb_drive_add_command(image);

        port = UsbPort::opening;
        try {
            const auto result = execute("human-monitor-command", {{"command-line", command}},
                                        deadline);
            const auto &text = result.get_ref<const std::string &>();

            if (text.substr(0, text.find_last_not_of(" \r\n\t") + 1) != "OK") {
                // Do not adopt a competing drive that won the ID after preflight.
                port = UsbPort::checking;
                require(inspect(image, deadline) == UsbPort::detached);
                port = UsbPort::detached;
                throw VoyemuError("USB_DRIVE", "drive image rejected: " + text);
            }
        } catch (const VoyemuError &error) {
            if (error.code() == "USB_DRIVE" && port == UsbPort::opening) {
                port = UsbPort::detached;
            }

            throw;
        }
    }

    UsbPort inspect(const std::filesystem::path &image, Clock::time_point deadline) {
        const bool present = device_present(deadline);
        const bool found = backend_present(image, present, deadline);

        require(!present || found);

        return present ? UsbPort::attached : found ? UsbPort::backend : UsbPort::detached;
    }

    bool backend_present(const std::filesystem::path &image, bool present,
                         Clock::time_point deadline) {
        const auto blocks = execute("query-block", nullptr, deadline);
        bool found = false;

        for (const auto &block : blocks) {
            require(block.contains("device") && block.at("device").is_string());
            const bool target = block.at("device") == usb_drive_block_id;
            const bool claimed = block.contains("qdev");
            require(!claimed || text(block, "qdev"));
            const auto owner = block.value("qdev", std::string{});
            const bool ours = owner == usb_drive_device_id || owner == device_path ||
                              owner.starts_with(std::string(device_path) + "/");
            require(!ours || target);

            if (!block.contains("inserted")) {
                require(!target);
                continue;
            }

            const auto &disk = block.at("inserted");
            require(text(disk, "file") && text(disk, "drv") && disk.contains("ro") &&
                    disk.at("ro").is_boolean());

            if (target) {
                require(!found && disk.at("file") == image.string() && disk.at("drv") == "raw" &&
                        disk.at("ro") == false && (present ? ours : !claimed));
                found = true;
            } else {
                require(disk.at("file") != image.string());
            }
        }

        return found;
    }

    // Only after inspect established an unclaimed backend of this image. HMP reports
    // errors as text even inside a successful QMP envelope.
    void release_backend(const std::filesystem::path &image, Clock::time_point deadline) {
        const auto result = execute(
                "human-monitor-command",
                {{"command-line", "drive_del " + std::string(usb_drive_block_id)}}, deadline);

        if (result.get_ref<const std::string &>().find_first_not_of(" \r\n\t") !=
                    std::string::npos ||
            inspect(image, deadline) != UsbPort::detached) {
            throw VoyemuError("USB_DRIVE_UNKNOWN", "USB backend release was not confirmed");
        }
    }

    void detach(const std::filesystem::path &image, Clock::time_point deadline) {
        execute("device_del", {{"id", usb_drive_device_id}}, deadline);
        try {
            // An old event can still be in the stream when device_del is sent. Retain
            // a fresh event even if it races the first still-present snapshot.
            do {
                while (!deleted_) {
                    observe(read(deadline));
                }
            } while (device_present(deadline));

            if (backend_present(image, false, deadline)) {
                throw VoyemuError("USB_DRIVE_UNKNOWN", "USB backend removal still pending");
            }
        } catch (const VoyemuError &error) {
            throw VoyemuError("USB_DRIVE_UNKNOWN",
                              "device removal was not confirmed: " + std::string(error.what()));
        }
    }

    static constexpr std::string_view device_path = "/machine/peripheral/voyemu-usb-stick";

    static void require(bool valid) {
        if (!valid) {
            throw VoyemuError("USB_DRIVE_UNKNOWN", "malformed or ambiguous QMP message");
        }
    }

    static bool text(const Json &object, const char *key) {
        return object.contains(key) && object.at(key).is_string() && object.at(key) != "";
    }

    bool device_present(Clock::time_point deadline) {
        const auto devices = execute("qom-list", {{"path", "/machine/peripheral"}}, deadline);
        std::set<std::string> names;

        for (const auto &property : devices) {
            require(text(property, "name") && text(property, "type") &&
                    names.insert(property.at("name").get<std::string>()).second);

            if (property.at("name") == usb_drive_device_id) {
                require(property.at("type") == "child<usb-storage>");
            }
        }

        return names.contains(std::string(usb_drive_device_id));
    }

    static void check_deadline(Clock::time_point deadline) {
        if (Clock::now() >= deadline) {
            throw VoyemuError("USB_DRIVE_UNKNOWN", "QMP deadline exceeded");
        }
    }

    void observe(const Json &message) {
        require(text(message, "event") && message.contains("timestamp") &&
                (!message.contains("data") || message.at("data").is_object()) &&
                message.size() == (message.contains("data") ? 3 : 2));
        const auto &stamp = message.at("timestamp");
        require(stamp.contains("seconds") && stamp.at("seconds").is_number_integer() &&
                stamp.contains("microseconds") && stamp.at("microseconds").is_number_integer() &&
                ((stamp.at("seconds") == -1 && stamp.at("microseconds") == -1) ||
                 (stamp.at("seconds") >= 0 && stamp.at("microseconds") >= 0 &&
                  stamp.at("microseconds") < 1000000)));

        if (message.at("event") == "DEVICE_DELETED") {
            require(message.contains("data"));
            const auto &data = message.at("data");
            require(text(data, "path") && (!data.contains("device") || text(data, "device")));

            if (data.contains("device") && data.at("device") == usb_drive_device_id) {
                require(data.at("path") == device_path);
                deleted_ = true;
            }
        }
    }

    Json read(Clock::time_point deadline) {
        check_deadline(deadline);
        // The default JSON parser silently replaces earlier fields on duplicate keys.
        std::vector<std::set<std::string>> keys;
        const auto unique = [&](int, Json::parse_event_t event, Json &field) {
            if (event == Json::parse_event_t::object_start) {
                keys.emplace_back();
            } else if (event == Json::parse_event_t::key) {
                require(!keys.empty() && keys.back().insert(field.get<std::string>()).second);
            } else if (event == Json::parse_event_t::object_end) {
                keys.pop_back();
            }

            return true;
        };
        auto value = Json::parse(stream_->read_line(remaining_ms(deadline)), unique, false);
        check_deadline(deadline);
        require(value.is_object());

        return value;
    }

    std::unique_ptr<QmpStream> stream_;
    bool deleted_ = false;
};
} // namespace voyemu::session_detail::usb

#pragma once
#include "error.hpp"
#include "model.hpp"
#include <set>
#include <string>
#include <vector>
namespace voyemu {
// One init service of the vehicle that the machine runs as the vehicle does: the service name, the
// pinned original init .rc file of the vehicle that declares and starts it, and the vendor init
// file of the machine that receives it.
struct VehicleService {
    std::string service, original, target;
};

// android.vehicle_services of profile.json lists the init services that the vehicle declares on a
// partition the machine does not take from the vehicle, such as its vendor partition. build
// carries each one from the original file into its own file under /vendor/etc/init, with the
// triggers that start it and without the other commands of those triggers. Fails with
// VEHICLE_SERVICE on an invalid declaration or an original that is not a pinned file.
inline std::vector<VehicleService> android_vehicle_services(const Json &definition) {
    std::vector<VehicleService> result;

    if (!definition.contains("android") || !definition.at("android").contains("vehicle_services")) {
        return result;
    }

    const auto &list = definition.at("android").at("vehicle_services");

    if (!list.is_array() || list.empty() || list.size() > 8) {
        throw VoyemuError("VEHICLE_SERVICE", "bounded vehicle service list required");
    }

    std::set<std::string> services, targets;

    for (const auto &item : list) {
        if (!item.is_object() || item.size() != 3 || !item.contains("service") ||
            !item.at("service").is_string() || !item.contains("original") ||
            !item.at("original").is_string() || !item.contains("target") ||
            !item.at("target").is_string()) {
            throw VoyemuError("VEHICLE_SERVICE", "service, original and target required");
        }

        VehicleService service{item.at("service").get<std::string>(),
                               item.at("original").get<std::string>(),
                               item.at("target").get<std::string>()};
        const auto &target = service.target;
        const std::string directory = "/vendor/etc/init/";

        if (!target.starts_with(directory) || !target.ends_with(".rc") ||
            target.size() <= directory.size() + 3 ||
            target.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.-", directory.size()) !=
                    std::string::npos) {
            throw VoyemuError("VEHICLE_SERVICE", "init file under /vendor/etc/init required");
        }

        if (!definition.contains("original") ||
            !definition.at("original").contains(service.original) ||
            definition.at("original").at(service.original).value("type", "file") != "file" ||
            !definition.at("original").at(service.original).contains("sha256")) {
            throw VoyemuError("VEHICLE_SERVICE", "pinned original file required");
        }

        if (!services.insert(service.service).second || !targets.insert(target).second) {
            throw VoyemuError("VEHICLE_SERVICE", "duplicate vehicle service");
        }

        result.push_back(std::move(service));
    }

    return result;
}
} // namespace voyemu

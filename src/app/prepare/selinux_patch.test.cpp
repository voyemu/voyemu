#include "selinux_patch.hpp"
#include "model.hpp"
#include "process.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
using namespace voyemu;

static void check(bool ok, const char *text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}

static bool rejects(std::string_view id, unsigned api, std::string_view input) {
    try {
        apply_selinux_context_patch(id, api, input);

        return false;
    } catch (...) {
        return true;
    }
}

int main(int argc, char **argv) {
    try {
        if (argc == 5 && std::string_view(argv[1]) == "--api30-policy") {
            auto read = [](const char *path) {
                std::ifstream source(path, std::ios::binary);
                check(bool(source), "API30 policy input required");

                return std::string{std::istreambuf_iterator<char>(source), {}};
            };
            const auto input = read(argv[2]), contexts = read(argv[3]);
            const auto output = apply_selinux_context_patch("selinux-services-api30", 30, input);
            const auto mapped = apply_selinux_context_patch("selinux-service-contexts-api30", 30,
                                                            contexts);
            check(output.starts_with(input) && mapped.starts_with(contexts),
                  "API30 append preserves all original policy/context bytes");
            check(output.find("(allow platform_app voyemu_cockpit_service") == std::string::npos,
                  "platform applications gain no cockpit service rule");

            for (const std::string name :
                 {"qg.canbus", "qg.setting", "qg.display_manager", "multidisplay", "multiwindow"}) {
                check(mapped.find(name + " u:object_r:voyemu_cockpit_service:s0\n") !=
                              std::string::npos,
                      "each proven published service mapped");
            }

            check(output.find(
                          "(allow system_app voyemu_cockpit_service (service_manager (add find)))") !=
                          std::string::npos,
                  "only current shared system UID can publish/find own type");
            check(output.substr(input.size()).find("su ") == std::string::npos &&
                          output.substr(input.size()).find("default_android_service") ==
                                  std::string::npos,
                  "no A9 su/default service carveouts");
            check(rejects("selinux-services-api30", 30, output) &&
                          rejects("selinux-service-contexts-api30", 30, mapped) &&
                          rejects("selinux-services-api30", 28, input) &&
                          rejects("selinux-service-contexts-api30", 28, contexts),
                  "API30 repeat and cross API reject");
            check(rejects("selinux-services-api30", 30, input + " ") &&
                          rejects("selinux-service-contexts-api30", 30, contexts + " "),
                  "API30 whole source pins required");
            const auto mapping = read(argv[4]);
            const auto hash = apply_selinux_context_patch("selinux-hash-api30", 30,
                                                          output + mapping);
            check(hash == "f1e41e034fbb8e72dbafd180f86188cee6e04facde570982f199160079bfe04f\n",
                  "API30 hash includes actual unchanged mapping");
            check(rejects("selinux-hash-api30", 30, output) &&
                          rejects("selinux-hash-api30", 30, input + mapping) &&
                          rejects("selinux-hash-api30", 30, output + mapping + " ") &&
                          rejects("selinux-hash-api30", 28, output + mapping),
                  "missing mapping/unpatched CIL/corrupt mapping/wrong API hash rejected");
            std::cout
                    << "exact API30 native service policy/context guards passed; guest compile unverified\n";

            return 0;
        }

        check(argc == 1, "no arguments expected");

        // API28 machines install the car SELinux files unchanged; no API28 transform remains.
        for (const auto *id : {"selinux-service-contexts-a9", "selinux-property-contexts-a9",
                               "selinux-hash-a9", "selinux-canbus-a9"}) {
            check(rejects(id, 28, "original\n"), "API28 SELinux transform rejected");
        }

        check(rejects("selinux-nvram-contexts-a9", 28, "old") &&
                      rejects("selinux-nvram-contexts-api30", 30, "old"),
              "the NVRAM store needs no file context recipe");
        check(rejects("unknown", 28, ""), "unknown policy transform rejected");
        std::cout << "API30 SELinux recipe identities passed\n";

        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';

        return 1;
    }
}

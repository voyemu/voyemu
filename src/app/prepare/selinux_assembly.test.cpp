#include "selinux_assembly.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace voyemu;

static void check(bool ok, const char *text) {
    if (!ok) {
        throw std::runtime_error(text);
    }
}

static bool has(const std::string &text, const std::string &line) {
    return text.find(line + "\n") != std::string::npos;
}

static bool rejected(const auto &call) {
    try {
        call();
    } catch (const std::runtime_error &) {
        return true;
    }

    return false;
}

int main() {
    try {
        const std::string
                machine_platform =
                        "; machine platform\n"
                        "(type kernel)\n"
                        "(typeattribute domain)\n"
                        "(typeattribute dev_type)\n"
                        "(typeattribute base_typeattr_1)\n"
                        "(typeattributeset base_typeattr_1 ((and (domain) ((not (kernel))))))\n"
                        "(genfscon sysfs /shared (u object_r kernel ((s0) (s0))))\n",
                machine_vendor = "(type hal_audio_default)\n"
                                 "(roletype object_r hal_audio_default)\n"
                                 "(type can_device)\n"
                                 "(allow hal_audio_default kernel (fd (use)))\n",
                emulator_public = "(typeattribute base_typeattr_7_30_0)\n"
                                  "(typeattributeset base_typeattr_7_30_0 ((and "
                                  "(domain) ((not (base_typeattr_8_30_0))))))\n"
                                  "(typeattributeset base_typeattr_8_30_0 "
                                  "((kernel)))\n",
                emulator = "(type hal_audio_default)\n"
                           "(roletype object_r hal_audio_default)\n"
                           "(type qemu_device)\n"
                           "(roletype object_r qemu_device)\n"
                           "(typeattributeset dev_type (qemu_device))\n"
                           "(allow hal_audio_default kernel (fd (use)))\n"
                           "(allow  hal_audio_default\n  qemu_device (chr_file (read)))\n"
                           "(allow hal_audio_default kernel (file (write)))\n"
                           "(neverallow hal_audio_default kernel (file (write)))\n"
                           "(expandtypeattribute (dev_type) true)\n"
                           "(typeattribute base_typeattr_1)\n"
                           "(typeattributeset base_typeattr_1 ((and (domain) ((not "
                           "(qemu_device))))))\n"
                           "(allow base_typeattr_1 qemu_device (chr_file (getattr)))\n"
                           "(allow base_typeattr_7_30_0 qemu_device (chr_file (ioctl)))\n"
                           "(genfscon sysfs /shared (u object_r qemu_device ((s0) (s0))))\n"
                           "(genfscon sysfs /goldfish (u object_r qemu_device ((s0) "
                           "(s0))))\n";
        const auto layer = odm_policy_layer(emulator, {machine_platform, machine_vendor},
                                            emulator_public);
        const auto &cil = layer.text;

        // Names the machine declares and statements it already has stay the machine's.
        check(cil.find("(type hal_audio_default)") == std::string::npos &&
                      cil.find("(roletype object_r hal_audio_default)") == std::string::npos &&
                      cil.find("(fd (use))") == std::string::npos,
              "machine declarations and statements win");
        // Everything else of the emulator is added, including its rules for machine domains.
        check(has(cil, "(type qemu_device)") &&
                      has(cil, "(typeattributeset dev_type (qemu_device))") &&
                      has(cil, "(allow  hal_audio_default\n  qemu_device (chr_file (read)))") &&
                      has(cil, "(allow hal_audio_default kernel (file (write)))"),
              "emulator statements added");
        check(cil.find("neverallow") == std::string::npos &&
                      cil.find("expandtypeattribute") == std::string::npos,
              "checks and attribute expansion left out");
        check(has(cil, "(genfscon sysfs /goldfish (u object_r qemu_device ((s0) (s0))))") &&
                      cil.find("/shared") == std::string::npos,
              "genfscon only for paths the machine does not label");
        // Generated attributes are renamed; those of the public policy are copied with their
        // generated dependencies.
        check(has(cil, "(typeattribute odm_base_typeattr_1)") &&
                      has(cil, "(allow odm_base_typeattr_1 qemu_device (chr_file (getattr)))") &&
                      has(cil, "(typeattribute odm_base_typeattr_7_30_0)") &&
                      has(cil, "(typeattribute odm_base_typeattr_8_30_0)") &&
                      has(cil, "(typeattributeset odm_base_typeattr_8_30_0 ((kernel)))") &&
                      cil.find(" base_typeattr_") == std::string::npos &&
                      cil.find("(base_typeattr_") == std::string::npos,
              "generated attributes renamed and completed");
        check(rejected([&] {
                  (void)odm_policy_layer("(allow base_typeattr_9_30_0 kernel (file (read)))\n",
                                         {machine_platform}, emulator_public);
              }),
              "generated attribute without definition rejected");

        for (const auto *bad : {"(allow kernel\n", "allow x y\n", "(allow x y))\n"}) {
            check(rejected([&] {
                      (void)odm_policy_layer(bad, {machine_platform});
                  }),
                  "malformed CIL rejected");
        }

        // The Voyemu layer drops what the machine declares, such as a device type.
        const auto voyemu = odm_policy_layer("(type can_device)\n(type can_simulator)\n",
                                             {machine_platform, machine_vendor});
        check(voyemu.text == "(type can_simulator)\n" && voyemu.dropped == 1, "Voyemu layer");
        // Contexts: emulator entries whose key no machine file has and whose type is declared.
        const auto files = odm_contexts_layer(
                SelinuxContexts::file,
                "# comment\n"
                "/vendor(/.*)? u:object_r:other:s0\n"
                "/dev/goldfish_pipe u:object_r:qemu_device:s0\n"
                "/dev/unknown u:object_r:not_declared:s0\n"
                "/dev/qg -s u:object_r:qemu_device:s0\n",
                {"/vendor(/.*)? u:object_r:vendor_file:s0\n", "/dev/qg u:object_r:kernel:s0\n"},
                {machine_platform, machine_vendor, cil});
        check(files.text == "/dev/goldfish_pipe u:object_r:qemu_device:s0\n"
                            "/dev/qg -s u:object_r:qemu_device:s0\n" &&
                      files.kept == 2 && files.dropped == 2,
              "file contexts layer");
        const auto properties = odm_contexts_layer(
                SelinuxContexts::property,
                "qg. u:object_r:qemu_device:s0\nqemu. u:object_r:qemu_device:s0\n",
                {"qg. u:object_r:kernel:s0\n"}, {machine_platform, cil});
        check(properties.text == "qemu. u:object_r:qemu_device:s0\n", "property contexts layer");
        const auto seapp =
                odm_contexts_layer(SelinuxContexts::seapp,
                                   "user=_app seinfo=qg name=a domain=kernel\n"
                                   "user=_app name=b domain=kernel type=qemu_device\n",
                                   {"user=_app seinfo=qg name=a domain=hal_audio_default\n"},
                                   {machine_platform, machine_vendor, cil});
        check(seapp.text == "user=_app name=b domain=kernel type=qemu_device\n",
              "seapp contexts layer");
        // A profile can drop a machine key, such as a virtual disk with another role in the
        // emulator; then the ODM layer carries the emulator entry.
        const std::string disks = "/dev/block/vda u:object_r:kernel:s0\n"
                                  "/dev/block/vdc u:object_r:kernel:s0\n";
        const auto without = machine_contexts_without(SelinuxContexts::file, disks,
                                                      {"/dev/block/vdc"});
        check(without == "/dev/block/vda u:object_r:kernel:s0\n", "machine key excluded");
        check(odm_contexts_layer(SelinuxContexts::file,
                                 "/dev/block/vdc u:object_r:qemu_device:s0\n", {without},
                                 {machine_platform, cil})
                              .text == "/dev/block/vdc u:object_r:qemu_device:s0\n",
              "emulator entry for an excluded key");
        check(rejected([&] {
                  (void)machine_contexts_without(SelinuxContexts::file, disks, {"/dev/block/vdz"});
              }),
              "unmatched machine exclusion rejected");
        // A root directory gets the label restorecon gives it under the vehicle contexts.
        const std::string roots = "/(.*)? u:object_r:rootfs:s0\n"
                                  "/private(/.*)? u:object_r:qg_data_file:s0\n"
                                  "/private/configs -- u:object_r:system_file:s0\n"
                                  "/logcache u:object_r:qg_data_file:s0\n"
                                  "/logcache(/.*)? u:object_r:kernel:s0\n";
        check(file_context_directory_label(roots, "/private/configs/token") ==
                              "u:object_r:qg_data_file:s0" &&
                      file_context_directory_label(roots, "/private/configs") ==
                              "u:object_r:qg_data_file:s0" &&
                      file_context_directory_label(roots, "/logcache") ==
                              "u:object_r:qg_data_file:s0" &&
                      file_context_directory_label(roots, "/privatex") == "u:object_r:rootfs:s0",
              "directory label of the vehicle contexts");
        check(rejected([&] {
                  (void)file_context_directory_label("/data(/.*)? u:object_r:kernel:s0\n",
                                                     "/private");
              }),
              "unlabeled directory rejected");
        std::cout << "selinux_assembly: PASS\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << "selinux_assembly: FAIL " << error.what() << "\n";

        return 1;
    }
}

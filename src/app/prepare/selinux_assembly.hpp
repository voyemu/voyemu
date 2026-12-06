#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
namespace voyemu {
struct SelinuxLayer {
    std::string text;
    std::size_t kept = 0, dropped = 0;
};

// The guest installs the machine SELinux files unchanged and adds one layer on top, the ODM
// policy. This returns the statements of additions, the emulator vendor policy or the Voyemu
// policy, that the machine policies lack: neverallow checks, expandtypeattribute statements,
// declarations of names the machine declares, genfscon statements for file systems and paths the
// machine labels and statements identical to a machine statement are left out, so on a shared
// name the machine wins. Generated base_typeattr attributes are renamed to odm_base_typeattr,
// because each policy numbers them independently; a generated attribute the additions use but do
// not define is copied, renamed, from generated_definitions, the public policy the additions were
// built against.
SelinuxLayer odm_policy_layer(std::string_view additions,
                              const std::vector<std::string_view> &machine_policies,
                              std::string_view generated_definitions = {});

enum class SelinuxContexts {
    file,
    property,
    service,
    seapp
};

// Returns the entries of an emulator contexts file whose key no machine contexts file of the same
// kind has and whose label names a type the policies declare, for the ODM contexts file. The
// machine files stay unchanged, so a machine key never gets a second label.
SelinuxLayer odm_contexts_layer(SelinuxContexts kind, std::string_view emulator,
                                const std::vector<std::string_view> &machine_contexts,
                                const std::vector<std::string_view> &policies);

// Returns a machine contexts file without the entries of excluded_keys. A profile excludes a
// machine key only where the guest cannot work with the machine label, such as a virtual disk
// whose role differs between the car and the emulator; the emulator entry for the key then comes
// through the ODM layer. A key that matches no entry is rejected.
std::string machine_contexts_without(SelinuxContexts kind, std::string_view machine,
                                     const std::vector<std::string> &excluded_keys);

// Returns the label that file contexts give the directory path, as restorecon would: an entry
// without regular expression characters that names the path wins, otherwise the last entry whose
// expression matches the whole path. Entries for other file types do not apply. A path that no
// entry labels is rejected.
std::string file_context_directory_label(std::string_view contexts, std::string_view path);
} // namespace voyemu

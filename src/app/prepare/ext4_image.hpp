#pragma once
#include "model.hpp"
#include <map>
namespace voyemu {
// The permission bits, owner and SELinux label (empty when absent) of an extracted inode.
struct Ext4Inode {
    unsigned mode{}, uid{}, gid{};
    std::string label;
};
// Read-only extraction from a pinned raw ext4 filesystem or its single GPT partition.
// Paths are inside the filesystem, not host paths; aliases and unsupported features fail closed.
// inodes, when given, receives the inode of each requested path.
// pinned_bytes, when given, holds the exact pinned size of requested paths; such a file may exceed
// the default per-file budget up to 512 MiB and must have exactly its pinned size.
Json extract_pinned_ext4_files(const std::filesystem::path &image, const std::string &image_sha256,
                               const std::vector<std::string> &paths,
                               const std::filesystem::path &destination,
                               std::uint64_t reserve_bytes = 20ULL << 30,
                               std::string_view logical_partition = {},
                               std::map<std::string, Ext4Inode> *inodes = nullptr,
                               const std::map<std::string, std::uint64_t> *pinned_bytes = nullptr);
// One entry of the canonical content manifest of a system partition: the path inside the
// filesystem ("/" for its root), the type, permission bits and owner, the symlink target, the file
// SHA-256, the SELinux label and the normalized file capability, each empty when absent.
struct SystemBaseEntry {
    enum class Kind {
        directory,
        file,
        symlink,
        other
    };
    std::string path;
    Kind kind{};
    unsigned perms{}, uid{}, gid{};
    std::string link, sha256, label, capability;
};
// Walks the whole tree of a pinned raw ext4 image without mounting it: the metadata of every
// entry, its security.selinux and security.capability attributes, symlink targets and file
// hashes, sorted by the bytes of the path. Fails with EXT4_IMAGE on an unsupported layout.
std::vector<SystemBaseEntry> read_pinned_ext4_tree(const std::filesystem::path &image,
                                                   const std::string &image_sha256);
// The canonical manifest text, one line per entry with the tab-separated kind, permission bits,
// uid, gid, label, capability, symlink target, SHA-256 and path; equal texts are the same base.
std::string system_base_manifest_text(const std::vector<SystemBaseEntry> &entries);
// A security.capability value of revision 2, or of revision 3 with root id 0, as
// "permitted=HEX,inheritable=HEX,effective=0|1" with 16 lowercase hex digits per set.
std::string normalized_file_capability(std::string_view value);
} // namespace voyemu

#pragma once
#include "lp_image.hpp"
#include "model.hpp"
#include <functional>
#include <map>
namespace voyemu {
// The permission bits, owner and SELinux label (empty when absent) of an extracted inode.
struct Ext4Inode {
    unsigned mode{}, uid{}, gid{};
    std::string label;
};
// Hashes an image to extract in batches against its pin once, with a "verify" progress meter, and
// returns its cache_file_identity for the image_identity of extract_pinned_ext4_files.
Json verify_pinned_ext4_image(const std::filesystem::path &image, const std::string &image_sha256);
// Read-only extraction from a pinned ext4 filesystem, GPT or logical partition.
// Paths are inside the filesystem, not host paths; aliases and unsupported features fail closed.
// inodes, when given, receives the inode of each requested path.
// pinned_bytes, when given, holds the exact pinned size of requested paths; such a file may exceed
// the default per-file budget up to 512 MiB and must have exactly its pinned size.
// The image is hashed on entry and must keep its cache_file_identity until the receipt is written.
// image_identity, when given, is the cache_file_identity of an image that the caller has verified
// against image_sha256; the image must still have it and is not hashed again, so that the batches
// of one large image cost one hash.
Json extract_pinned_ext4_files(const std::filesystem::path &image, const std::string &image_sha256,
                               const std::vector<std::string> &paths,
                               const std::filesystem::path &destination,
                               std::uint64_t reserve_bytes = 20ULL << 30,
                               std::string_view logical_partition = {},
                               std::map<std::string, Ext4Inode> *inodes = nullptr,
                               const std::map<std::string, std::uint64_t> *pinned_bytes = nullptr,
                               LpDeviceExtent extent = LpDeviceExtent::equal_gpt,
                               const Json *image_identity = nullptr);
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
// The byte progress of a tree walk: length receives the total once before advance receives the
// byte count of each hashed block.
struct Ext4TreeProgress {
    std::function<void(std::uint64_t)> length, advance;
};
// Walks the whole tree of a pinned raw ext4 image without mounting it: the metadata of every
// entry, its security.selinux and security.capability attributes, symlink targets and file
// hashes, sorted by the bytes of the path. The image is hashed before and after the walk; an empty
// image_sha256 with computed_sha256 accepts any image and stores its digest there. Fails with
// EXT4_IMAGE on an unsupported layout.
std::vector<SystemBaseEntry> read_pinned_ext4_tree(const std::filesystem::path &image,
                                                   const std::string &image_sha256,
                                                   const Ext4TreeProgress &progress = {},
                                                   std::string *computed_sha256 = nullptr);
// The canonical manifest text, one line per entry with the tab-separated kind, permission bits,
// uid, gid, label, capability, symlink target, SHA-256 and path; equal texts are the same base.
std::string system_base_manifest_text(const std::vector<SystemBaseEntry> &entries);
// A security.capability value of revision 2, or of revision 3 with root id 0, as
// "permitted=HEX,inheritable=HEX,effective=0|1" with 16 lowercase hex digits per set.
std::string normalized_file_capability(std::string_view value);
} // namespace voyemu

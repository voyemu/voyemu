#pragma once
#include "lp_image.hpp"
#include "model.hpp"
#include <map>
namespace voyemu {
// The permission bits and owner of an extracted inode.
struct Ext4Inode {
    unsigned mode{}, uid{}, gid{};
};
// Read-only extraction from a pinned ext4 filesystem, GPT or logical partition.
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
                               const std::map<std::string, std::uint64_t> *pinned_bytes = nullptr,
                               LpDeviceExtent extent = LpDeviceExtent::equal_gpt);
} // namespace voyemu

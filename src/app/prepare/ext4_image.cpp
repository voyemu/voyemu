#include "ext4_image.hpp"
#include "check.hpp"
#include "disk_space.hpp"
#include "error.hpp"
#include "lp_image.hpp"
#include "os/digest.hpp"
#include "process.hpp"
#include "quickboot.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <set>
namespace voyemu {
namespace {
[[noreturn]] void bad(const char *reason) {
    throw VoyemuError("EXT4_IMAGE", reason);
}

std::uint64_t number(std::string_view bytes, std::size_t offset, unsigned width) {
    if (offset > bytes.size() || width > bytes.size() - offset) {
        bad("metadata extent invalid");
    }

    std::uint64_t result = 0;

    for (unsigned i = 0; i < width; ++i) {
        result |= std::uint64_t(static_cast<unsigned char>(bytes[offset + i])) << (8 * i);
    }

    return result;
}

std::uint32_t crc32(std::string_view bytes) {
    std::uint32_t value = 0xffffffff;

    for (unsigned char c : bytes) {
        value ^= c;

        for (unsigned i = 0; i < 8; ++i) {
            value = (value >> 1) ^ (0xedb88320 & std::uint32_t(-std::int32_t(value & 1)));
        }
    }

    return value ^ 0xffffffff;
}

struct Image {
    std::ifstream stream;
    std::uint64_t bytes, offset = 0, partition_bytes = 0, blocks = 0;
    std::uint32_t block_size = 0, inodes = 0, inodes_per_group = 0, inode_size = 0,
                  descriptor_size = 0;
    bool wide = false, logical_view = false;

    explicit Image(const std::filesystem::path &file, const LpPartitionView *logical = nullptr)
        : stream(file, std::ios::binary), bytes(std::filesystem::file_size(file)) {
        if (!stream || bytes < 2048 || bytes > (16ULL << 30)) {
            bad("bounded image required");
        }

        partition_bytes = bytes;

        if (logical) {
            if (logical->bytes < 2048 || logical->offset > bytes ||
                logical->bytes > bytes - logical->offset) {
                bad("logical partition outside image");
            }

            offset = logical->offset;
            partition_bytes = logical->bytes;
            logical_view = true;
        } else if (number(read(1024, 1024), 56, 2) != 0xef53) {
            const auto header = read(512, 512);

            if (header.substr(0, 8) != "EFI PART" || number(header, 8, 4) != 0x10000 ||
                number(header, 12, 4) < 92 || number(header, 12, 4) > 512 ||
                number(header, 24, 8) != 1) {
                bad("raw ext4 or primary GPT required");
            }

            const auto header_size = static_cast<std::size_t>(number(header, 12, 4));
            auto checked = header.substr(0, header_size);
            std::fill(checked.begin() + 16, checked.begin() + 20, '\0');

            if (crc32(checked) != number(header, 16, 4)) {
                bad("GPT header CRC mismatch");
            }

            const auto table_lba = number(header, 72, 8), count = number(header, 80, 4),
                       width = number(header, 84, 4), first = number(header, 40, 8),
                       last = number(header, 48, 8);

            if (!count || count > 256 || width < 128 || width > 1024 || width % 8 ||
                table_lba > bytes / 512 || count * width > bytes - table_lba * 512 ||
                first > last || last >= bytes / 512 || number(header, 32, 8) >= bytes / 512) {
                bad("GPT table bounds invalid");
            }

            const auto table = read(table_lba * 512, static_cast<std::size_t>(count * width));

            if (crc32(table) != number(header, 88, 4)) {
                bad("GPT table CRC mismatch");
            }

            unsigned partitions = 0;

            for (std::size_t i = 0; i < count; ++i) {
                const auto entry = std::string_view(table).substr(i * width, width);

                if (entry.substr(0, 16) == std::string(16, '\0')) {
                    continue;
                }

                const auto begin = number(entry, 32, 8), end = number(entry, 40, 8);

                if (++partitions != 1 || begin < first || end > last || begin > end ||
                    end >= bytes / 512) {
                    bad("one bounded GPT data partition required");
                }

                offset = begin * 512;
                partition_bytes = (end - begin + 1) * 512;
            }

            if (partitions != 1) {
                bad("GPT data partition missing");
            }
        }

        const auto super = read(offset + 1024, 1024);

        if (number(super, 56, 2) != 0xef53 || number(super, 24, 4) > 2) {
            bad("supported ext4 superblock required");
        }

        block_size = 1024u << number(super, 24, 4);
        const auto incompatible = number(super, 96, 4);
        wide = (incompatible & 0x80) != 0;

        if (incompatible & ~std::uint64_t(0x2 | 0x40 | 0x80 | 0x200)) {
            bad("unsupported incompatible ext4 feature");
        }

        if (number(super, 100, 4) & 0x200) {
            bad("bigalloc ext4 unsupported");
        }

        blocks = number(super, 4, 4) | (wide ? number(super, 0x150, 4) << 32 : 0);
        inodes = static_cast<std::uint32_t>(number(super, 0, 4));
        inodes_per_group = static_cast<std::uint32_t>(number(super, 40, 4));
        inode_size = static_cast<std::uint32_t>(number(super, 88, 2));
        descriptor_size = wide ? static_cast<std::uint32_t>(number(super, 254, 2)) : 32;

        if (!blocks || blocks > partition_bytes / block_size || !inodes || !inodes_per_group ||
            inode_size < 128 || inode_size > block_size || inode_size % 4 ||
            descriptor_size < (wide ? 64u : 32u) || descriptor_size > block_size ||
            descriptor_size % 8 || number(super, 20, 4) != (block_size == 1024 ? 1u : 0u)) {
            bad("filesystem bounds invalid");
        }
    }

    std::string read(std::uint64_t at, std::size_t count) {
        if (logical_view && (at < offset || at - offset > partition_bytes ||
                             count > partition_bytes - (at - offset))) {
            bad("read outside logical partition");
        }

        if (at > bytes || count > bytes - at || count > (256ULL << 20)) {
            bad("image read exceeds bound");
        }

        std::string result(count, '\0');
        stream.clear();
        stream.seekg(static_cast<std::streamoff>(at));
        stream.read(result.data(), static_cast<std::streamsize>(count));

        if (static_cast<std::size_t>(stream.gcount()) != count) {
            bad("short image read");
        }

        return result;
    }

    std::string inode(std::uint32_t id) {
        if (!id || id > inodes) {
            bad("inode outside table");
        }

        const auto group = (id - 1) / inodes_per_group, index = (id - 1) % inodes_per_group;
        const auto descriptor = read(offset + (block_size == 1024 ? 2ULL : 1ULL) * block_size +
                                             std::uint64_t(group) * descriptor_size,
                                     descriptor_size);
        const auto table = number(descriptor, 8, 4) | (wide ? number(descriptor, 40, 4) << 32 : 0);

        if (!table || table >= blocks) {
            bad("inode table block outside filesystem");
        }

        const auto at = table * block_size + std::uint64_t(index) * inode_size;

        if (at > partition_bytes || inode_size > partition_bytes - at) {
            bad("inode outside partition");
        }

        return read(offset + at, inode_size);
    }

    struct Extent {
        std::uint64_t logical, physical, count;
        bool unwritten;
    };

    void extents(std::string_view node, unsigned expected, std::set<std::uint64_t> &visited,
                 std::vector<Extent> &result) {
        if (node.size() < 12 || number(node, 0, 2) != 0xf30a || number(node, 6, 2) != expected ||
            expected > 5) {
            bad("invalid extent tree");
        }

        const auto count = number(node, 2, 2), capacity = number(node, 4, 2);

        if (count > capacity || capacity > (node.size() - 12) / 12 ||
            result.size() + count > 65536) {
            bad("extent count outside node");
        }

        std::uint64_t previous = 0;

        for (unsigned i = 0; i < count; ++i) {
            const auto at = 12 + i * 12;
            const auto logical = number(node, at, 4);

            if (i && logical <= previous) {
                bad("unsorted extents");
            }

            previous = logical;

            if (expected) {
                const auto block = number(node, at + 4, 4) | (number(node, at + 8, 2) << 32);

                if (!block || block >= blocks || !visited.insert(block).second ||
                    visited.size() > 65536) {
                    bad("extent node outside filesystem or cyclic");
                }

                const auto child = read(offset + block * block_size, block_size);
                extents(child, expected - 1, visited, result);
            } else {
                const auto encoded = number(node, at + 4, 2),
                           physical = number(node, at + 8, 4) | (number(node, at + 6, 2) << 32);
                const bool unwritten = encoded > 32768;
                const auto length = unwritten ? encoded - 32768 : encoded;

                if (!length || !physical || physical >= blocks || length > blocks - physical) {
                    bad("extent data outside filesystem");
                }

                result.push_back({logical, physical, length, unwritten});
            }
        }
    }

    std::string content(const std::string &record, std::uint64_t maximum) {
        const auto size = number(record, 4, 4) | (number(record, 108, 4) << 32);

        if (size > maximum) {
            bad("file outside extraction budget");
        }

        if ((number(record, 32, 4) & 0x80000) == 0) {
            bad("non-extent or inline inode unsupported");
        }

        std::vector<Extent> mapped;
        std::set<std::uint64_t> visited;
        extents(std::string_view(record).substr(40, 60),
                static_cast<unsigned>(number(record, 46, 2)), visited, mapped);
        std::sort(mapped.begin(), mapped.end(), [](const auto &a, const auto &b) {
            return a.logical < b.logical;
        });
        std::uint64_t end = 0;
        std::string output(static_cast<std::size_t>(size), '\0');

        for (const auto &item : mapped) {
            if (item.logical < end) {
                bad("overlapping logical extents");
            }

            end = item.logical + item.count;
            const auto start = item.logical * block_size;

            if (start >= size || item.unwritten) {
                continue;
            }

            const auto count = static_cast<std::size_t>(
                    std::min<std::uint64_t>(item.count * block_size, size - start));
            const auto payload = read(offset + item.physical * block_size, count);
            std::copy(payload.begin(), payload.end(),
                      output.begin() + static_cast<std::ptrdiff_t>(start));
        }

        return output;
    }

    std::vector<Extent> mapping(const std::string &record) {
        if ((number(record, 32, 4) & 0x80000) == 0) {
            bad("non-extent or inline inode unsupported");
        }

        std::vector<Extent> mapped;
        std::set<std::uint64_t> visited;
        extents(std::string_view(record).substr(40, 60),
                static_cast<unsigned>(number(record, 46, 2)), visited, mapped);
        std::sort(mapped.begin(), mapped.end(), [](const auto &a, const auto &b) {
            return a.logical < b.logical;
        });

        for (std::size_t i = 1; i < mapped.size(); ++i) {
            if (mapped[i].logical < mapped[i - 1].logical + mapped[i - 1].count) {
                bad("overlapping logical extents");
            }
        }

        return mapped;
    }

    // The SHA-256 of a regular file of any size, read in bounded chunks; holes and unwritten
    // extents read as zeros. advance receives the byte count of each hashed chunk.
    std::string hash(const std::string &record,
                     const std::function<void(std::uint64_t)> &advance = {}) {
        const auto size = number(record, 4, 4) | (number(record, 108, 4) << 32);
        os::Sha256 digest;
        const std::string zeros(1 << 20, '\0');
        std::uint64_t done = 0;
        const auto fill = [&](std::uint64_t until) {
            while (done < until) {
                const auto count = std::min<std::uint64_t>(until - done, zeros.size());
                digest.update(zeros.data(), static_cast<std::size_t>(count));
                done += count;

                if (advance) {
                    advance(count);
                }
            }
        };

        for (const auto &item : mapping(record)) {
            const auto start = item.logical * block_size;

            if (start >= size) {
                break;
            }

            fill(start);
            const auto end = std::min<std::uint64_t>(start + item.count * block_size, size);

            if (item.unwritten) {
                fill(end);
                continue;
            }

            for (std::uint64_t at = start; at < end;) {
                const auto count = std::min<std::uint64_t>(end - at, 64ULL << 20);
                const auto payload = read(offset + item.physical * block_size + (at - start),
                                          count);
                digest.update(payload.data(), payload.size());

                if (advance) {
                    advance(payload.size());
                }

                at += count;
                done = at;
            }
        }

        fill(size);

        return os::hex_digest(digest.finish());
    }

    // The target of a symlink: inline in the inode below 60 bytes, otherwise in its extents.
    std::string link_target(const std::string &record) {
        const auto size = number(record, 4, 4) | (number(record, 108, 4) << 32);

        if (!size || size > 4096) {
            bad("symlink target extent invalid");
        }

        if ((number(record, 32, 4) & 0x80000) == 0 && size < 60) {
            return record.substr(40, static_cast<std::size_t>(size));
        }

        return content(record, 4096);
    }

    // The security.selinux and security.capability values of an inode, from the extended
    // attributes inside the inode and in its attribute block.
    std::map<std::string, std::string> security(const std::string &record) {
        std::map<std::string, std::string> result;
        const auto entries = [&](std::string_view area, std::size_t first) {
            for (std::size_t at = first; at + 4 <= area.size() && number(area, at, 4) != 0;) {
                if (area.size() - at < 16) {
                    bad("extended attribute entry outside area");
                }

                const auto name_length = number(area, at, 1), index = number(area, at + 1, 1),
                           value_offset = number(area, at + 2, 2),
                           value_inode = number(area, at + 4, 4),
                           value_size = number(area, at + 8, 4);
                const auto length = (16 + name_length + 3) / 4 * 4;

                if (!name_length || length > area.size() - at) {
                    bad("extended attribute entry invalid");
                }

                const auto name = std::string(area.substr(at + 16, name_length));

                // Only a security attribute value is read and checked, so any other attribute,
                // such as one whose value lives in an inode of its own, is passed over.
                if (index == 6 && (name == "selinux" || name == "capability")) {
                    if (value_inode || value_offset > area.size() ||
                        value_size > area.size() - value_offset) {
                        bad("extended attribute value invalid");
                    }

                    if (result.contains(name)) {
                        bad("duplicate extended attribute");
                    }

                    result[name] = std::string(area.substr(value_offset, value_size));
                }

                at += length;
            }
        };

        if (inode_size > 128) {
            const auto extra = number(record, 128, 2);

            if (extra > inode_size - 128 || extra % 4) {
                bad("inode extra size invalid");
            }

            const auto header = 128 + extra;

            if (header + 4 <= inode_size && number(record, header, 4) == 0xea020000) {
                const auto area = std::string_view(record).substr(header + 4);
                entries(area, 0);
            }
        }

        const auto block = number(record, 104, 4) | (number(record, 118, 2) << 32);

        if (block) {
            if (block >= blocks) {
                bad("extended attribute block outside filesystem");
            }

            const auto area = read(offset + block * block_size, block_size);

            if (number(area, 0, 4) != 0xea020000 || number(area, 8, 4) != 1) {
                bad("extended attribute block invalid");
            }

            entries(area, 32);
        }

        return result;
    }

    // The named entries of a directory other than "." and "..", in on-disk order.
    std::vector<std::pair<std::string, std::uint32_t>> children(const std::string &record) {
        const auto entries = content(record, 16ULL << 20);
        std::vector<std::pair<std::string, std::uint32_t>> result;
        std::set<std::string> names;

        for (std::size_t at = 0; at < entries.size();) {
            if (entries.size() - at < 8) {
                bad("truncated directory entry");
            }

            const auto id = number(entries, at, 4), length = number(entries, at + 4, 2),
                       name_length = number(entries, at + 6, 1);

            if (length < 8 || length % 4 || length > entries.size() - at ||
                length > block_size - at % block_size || name_length > length - 8) {
                bad("directory entry extent invalid");
            }

            const auto name = entries.substr(at + 8, name_length);

            if (id && name != "." && name != "..") {
                // Control characters would break the line of the name in the manifest.
                const bool control = std::any_of(name.begin(), name.end(), [](char c) {
                    return static_cast<unsigned char>(c) < 0x20;
                });

                if (id > inodes || name.empty() || control || name.find('/') != std::string::npos ||
                    !names.insert(name).second) {
                    bad("duplicate directory name or invalid inode");
                }

                result.emplace_back(name, static_cast<std::uint32_t>(id));
            }

            at += static_cast<std::size_t>(length);
        }

        return result;
    }

    std::uint32_t lookup(std::string_view path) {
        std::uint32_t current = 2;
        std::size_t start = 1;

        while (start < path.size()) {
            const auto end = path.find('/', start);
            const auto part = path.substr(start, end == std::string_view::npos ? path.size() - start
                                                                               : end - start);
            const auto record = inode(current);

            if ((number(record, 0, 2) & 0170000) != 0040000) {
                bad("path component is not a directory");
            }

            const auto entries = content(record, 16ULL << 20);
            std::uint32_t found = 0;

            for (std::size_t at = 0; at < entries.size();) {
                if (entries.size() - at < 8) {
                    bad("truncated directory entry");
                }

                const auto id = number(entries, at, 4), length = number(entries, at + 4, 2),
                           name_length = number(entries, at + 6, 1);

                if (length < 8 || length % 4 || length > entries.size() - at ||
                    length > block_size - at % block_size || name_length > length - 8) {
                    bad("directory entry extent invalid");
                }

                if (id && std::string_view(entries).substr(at + 8, name_length) == part) {
                    if (found || id > inodes) {
                        bad("duplicate directory name or invalid inode");
                    }

                    found = static_cast<std::uint32_t>(id);
                }

                at += static_cast<std::size_t>(length);
            }

            if (!found) {
                bad("requested file not found");
            }

            current = found;

            if (end == std::string_view::npos) {
                break;
            }

            start = end + 1;
        }

        return current;
    }
};

std::string safe_path(const std::string &value) {
    if (value.size() < 2 || value.size() > 1024 || value.front() != '/' || value.back() == '/' ||
        value.find_first_of("\\:\r\n\t") != std::string::npos ||
        value.find("//") != std::string::npos) {
        bad("absolute filesystem path required");
    }

    const std::filesystem::path path(value);

    if (path.lexically_normal() != path) {
        bad("noncanonical filesystem path");
    }

    for (const auto &component : path.relative_path()) {
        if (component == "." || component == ".." || component.empty()) {
            bad("path traversal rejected");
        }
    }

    return value.substr(1);
}

Ext4Inode inode_metadata(const std::string &record,
                         const std::map<std::string, std::string> &attributes) {
    const auto label = attributes.find("selinux");

    return {static_cast<unsigned>(number(record, 0, 2) & 07777),
            static_cast<unsigned>(number(record, 2, 2) | number(record, 120, 2) << 16),
            static_cast<unsigned>(number(record, 24, 2) | number(record, 122, 2) << 16),
            label == attributes.end() ? std::string{}
                                      : label->second.substr(0, label->second.find('\0')),
            number(record, 4, 4) | (number(record, 108, 4) << 32)};
}
} // namespace

Json extract_pinned_ext4_files(const std::filesystem::path &image, const std::string &pin,
                               const std::vector<std::string> &paths,
                               const std::filesystem::path &destination, std::uint64_t reserve,
                               std::string_view logical_partition,
                               std::map<std::string, Ext4Inode> *inodes,
                               const std::map<std::string, std::uint64_t> *pinned_bytes) {
    if (!sha256_text(pin) || paths.empty() || paths.size() > 256) {
        bad("bounded pinned extraction required");
    }

    std::set<std::string> unique;

    for (const auto &path : paths) {
        if (!unique.insert(safe_path(path)).second) {
            bad("duplicate extraction path");
        }
    }

    if (!image.is_absolute() ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(image)) ||
        std::filesystem::hard_link_count(image) != 1 || !destination.is_absolute() ||
        destination.lexically_normal() != destination || std::filesystem::exists(destination) ||
        std::filesystem::is_symlink(destination)) {
        bad("ordinary image and fresh destination required");
    }

    const auto epoch = cache_file_identity(image);

    if (sha256_file(image) != pin) {
        bad("image differs from SHA pin");
    }

    const bool raw_vendor = logical_partition == "vendor";
    LpPartitionView view;

    if (!logical_partition.empty() && !raw_vendor) {
        if (logical_partition != "system" && logical_partition != "system_ext") {
            bad("unsupported logical partition selection");
        }

        view = read_lp_partition(image, pin, logical_partition);
    }

    Image filesystem(image, logical_partition.empty() || raw_vendor ? nullptr : &view);
    struct Item {
        std::string path, bytes;
    };
    std::vector<Item> requested;
    std::uint64_t total = 0;

    for (const auto &path : paths) {
        if (raw_vendor && !path.starts_with("/vendor/")) {
            bad("vendor mount path required");
        }

        const auto record = filesystem.inode(filesystem.lookup(raw_vendor ? path.substr(7) : path));

        if ((number(record, 0, 2) & 0170000) != 0100000) {
            bad("requested inode is not a regular file; aliases unsupported");
        }

        if (inodes) {
            (*inodes)[path] = inode_metadata(record, filesystem.security(record));
        }

        const std::uint64_t *pinned = nullptr;

        if (pinned_bytes) {
            if (const auto found = pinned_bytes->find(path); found != pinned_bytes->end()) {
                pinned = &found->second;
            }
        }

        if (pinned && *pinned > (512ULL << 20)) {
            bad("pinned file exceeds extraction maximum");
        }

        auto bytes = filesystem.content(record,
                                        pinned ? *pinned : (raw_vendor ? 512ULL : 256ULL) << 20);

        if (pinned && bytes.size() != *pinned) {
            bad("extracted file differs from its pinned size");
        }

        if (bytes.size() > (512ULL << 20) - total) {
            bad("combined extraction exceeds maximum");
        }

        total += bytes.size();
        requested.push_back({safe_path(path), std::move(bytes)});
    }

    auto ancestor = destination.parent_path();

    while (!std::filesystem::exists(ancestor)) {
        ancestor = ancestor.parent_path();
    }

    require_disk_space("EXT4_IMAGE", ancestor, total, reserve);

    ensure_private_directory(destination.parent_path());

    if (!std::filesystem::create_directory(destination)) {
        bad("exclusive destination creation failed");
    }

    const auto token = random_token();
    write_private_json(destination / ".owner.json", {{"token", token}});
    struct Cleanup {
        std::filesystem::path path;
        std::string token;
        bool published = false;

        ~Cleanup() {
            if (published) {
                return;
            }

            try {
                if (read_private_json(path / ".owner.json").at("token") == token) {
                    std::filesystem::remove_all(path);
                }
            } catch (...) { /* Ignored: cleanup of owned temporary state is best-effort. */
            }
        }
    } cleanup{destination, token};
    Json files = Json::object();

    for (const auto &item : requested) {
        const auto output = destination / item.path;
        ensure_private_directory(output.parent_path());
        std::ofstream stream(output, std::ios::binary | std::ios::out);
        stream.write(item.bytes.data(), static_cast<std::streamsize>(item.bytes.size()));
        stream.close();
        const auto hash = sha256_bytes(item.bytes);

        if (!stream || sha256_file(output) != hash) {
            bad("incomplete output write");
        }

        files[item.path] = {{"bytes", item.bytes.size()}, {"sha256", hash}};
    }

    if (cache_file_identity(image) != epoch || sha256_file(image) != pin) {
        bad("source changed during extraction");
    }

    Json result = {{"schema", 1},
                   {"image_sha256", pin},
                   {"partition_offset", filesystem.offset},
                   {"block_size", filesystem.block_size},
                   {"files", files},
                   {"bytes", total},
                   {"native", true},
                   {"filesystem_mounted", false}};

    if (raw_vendor) {
        result["logical_partition"] = "vendor";
        result["logical_partition_bytes"] = std::filesystem::file_size(image);
    } else if (!logical_partition.empty()) {
        result["logical_partition"] = view.name;
        result["logical_partition_bytes"] = view.bytes;
        result["lp_metadata_sha256"] = view.metadata_sha256;
    }

    write_private_json(destination / "receipt.json", result);
    std::filesystem::remove(destination / ".owner.json");
    cleanup.published = true;

    return result;
}

std::map<std::string, Ext4Inode> read_pinned_ext4_inodes(const std::filesystem::path &image,
                                                         const std::string &pin,
                                                         const std::vector<std::string> &paths) {
    if (!sha256_text(pin) || paths.empty() || paths.size() > 65536) {
        bad("bounded pinned inode read required");
    }

    if (!image.is_absolute() ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(image))) {
        bad("ordinary image required");
    }

    const auto epoch = cache_file_identity(image);

    if (sha256_file(image) != pin) {
        bad("image differs from SHA pin");
    }

    Image filesystem(image, nullptr);
    std::map<std::string, Ext4Inode> result;

    for (const auto &path : paths) {
        (void)safe_path(path);
        const auto record = filesystem.inode(filesystem.lookup(path));

        if ((number(record, 0, 2) & 0170000) != 0100000) {
            bad("requested inode is not a regular file; aliases unsupported");
        }

        if (!result.emplace(path, inode_metadata(record, filesystem.security(record))).second) {
            bad("duplicate inode path");
        }
    }

    if (cache_file_identity(image) != epoch) {
        bad("source changed during inode read");
    }

    return result;
}

std::string normalized_file_capability(std::string_view value) {
    if (value.size() != 20 && value.size() != 24) {
        bad("file capability revision 2 or 3 required");
    }

    const auto magic = number(value, 0, 4);
    const auto revision = magic & 0xff000000;

    if ((magic & ~std::uint64_t(0xff000001)) ||
        (revision == 0x02000000 ? value.size() != 20
                                : revision != 0x03000000 || number(value, 20, 4) != 0)) {
        bad("unsupported file capability");
    }

    const auto permitted = number(value, 4, 4) | (number(value, 12, 4) << 32),
               inheritable = number(value, 8, 4) | (number(value, 16, 4) << 32);
    const auto hex = [](std::uint64_t set) {
        std::string text(16, '0');

        for (int i = 15; i >= 0; --i, set >>= 4) {
            text[static_cast<std::size_t>(i)] = "0123456789abcdef"[set & 15];
        }

        return text;
    };

    return "permitted=" + hex(permitted) + ",inheritable=" + hex(inheritable) +
           ",effective=" + ((magic & 1) ? "1" : "0");
}

std::vector<SystemBaseEntry> read_pinned_ext4_tree(const std::filesystem::path &image,
                                                   const std::string &pin,
                                                   const Ext4TreeProgress &progress,
                                                   std::string *computed_sha256) {
    if (!(sha256_text(pin) || (pin.empty() && computed_sha256)) || !image.is_absolute() ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(image)) ||
        std::filesystem::hard_link_count(image) != 1) {
        bad("ordinary pinned image required");
    }

    // The metadata walk runs first so the meter knows its total; the bounded reader fails closed on
    // any layout, and nothing is returned unless the image matches its pin before and after.
    const auto epoch = cache_file_identity(image);
    const auto image_bytes = std::filesystem::file_size(image);
    Image filesystem(image);
    std::vector<SystemBaseEntry> result;
    std::vector<std::pair<std::size_t, std::uint32_t>> files;
    std::uint64_t file_bytes = 0;
    std::set<std::uint32_t> directories;
    std::vector<std::pair<std::string, std::uint32_t>> pending{{"/", 2}};

    while (!pending.empty()) {
        const auto [path, id] = pending.back();
        pending.pop_back();

        if (result.size() >= (1U << 20)) {
            bad("tree exceeds the entry bound");
        }

        const auto record = filesystem.inode(id);
        const auto mode = static_cast<unsigned>(number(record, 0, 2));
        SystemBaseEntry entry;
        entry.path = path;
        entry.perms = mode & 07777;
        entry.uid = static_cast<unsigned>(number(record, 2, 2) | number(record, 120, 2) << 16);
        entry.gid = static_cast<unsigned>(number(record, 24, 2) | number(record, 122, 2) << 16);
        const auto attributes = filesystem.security(record);

        if (const auto label = attributes.find("selinux"); label != attributes.end()) {
            entry.label = label->second.substr(0, label->second.find('\0'));
        }

        if (const auto capability = attributes.find("capability"); capability != attributes.end()) {
            entry.capability = normalized_file_capability(capability->second);
        }

        switch (mode & 0170000) {
        case 0040000:
            entry.kind = SystemBaseEntry::Kind::directory;

            if (!directories.insert(id).second) {
                bad("directory reached twice");
            }

            for (const auto &[name, child] : filesystem.children(record)) {
                pending.emplace_back((path == "/" ? path : path + "/") + name, child);
            }

            break;
        case 0100000:
            entry.kind = SystemBaseEntry::Kind::file;
            files.emplace_back(result.size(), id);
            file_bytes += number(record, 4, 4) | (number(record, 108, 4) << 32);
            break;
        case 0120000:
            entry.kind = SystemBaseEntry::Kind::symlink;
            entry.link = filesystem.link_target(record);
            break;
        default:
            entry.kind = SystemBaseEntry::Kind::other;
        }

        result.push_back(std::move(entry));
    }

    const auto advance = progress.advance
                                 ? progress.advance
                                 : std::function<void(std::uint64_t)>([](std::uint64_t) {});

    if (progress.length) {
        progress.length(2 * image_bytes + file_bytes);
    }

    const auto digest = sha256_file(image, advance);

    if (!pin.empty() && digest != pin) {
        bad("image differs from SHA pin");
    }

    for (const auto &[index, id] : files) {
        result[index].sha256 = filesystem.hash(filesystem.inode(id), advance);
    }

    if (cache_file_identity(image) != epoch || sha256_file(image, advance) != digest) {
        bad("source changed during the tree walk");
    }

    if (computed_sha256) {
        *computed_sha256 = digest;
    }

    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a.path < b.path;
    });

    return result;
}

std::string system_base_manifest_text(const std::vector<SystemBaseEntry> &entries) {
    static constexpr const char *kinds[] = {"DIRECTORY", "FILE", "SYMLINK", "OTHER"};
    std::string text;

    for (const auto &entry : entries) {
        char perms[16];
        std::snprintf(perms, sizeof perms, "%o", entry.perms);
        // The path comes last, so a path with any character keeps the other fields in place.
        text += std::string(kinds[static_cast<int>(entry.kind)]) + '\t' + perms + '\t' +
                std::to_string(entry.uid) + '\t' + std::to_string(entry.gid) + '\t' + entry.label +
                '\t' + entry.capability + '\t' + entry.link + '\t' + entry.sha256 + '\t' +
                entry.path + '\n';
    }

    return text;
}
} // namespace voyemu

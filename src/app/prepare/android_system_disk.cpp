#include "android_system_disk.hpp"
#include "error.hpp"
#include "process.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>
namespace voyemu {
namespace {
void need(bool condition, const char *message) {
    if (!condition) {
        throw VoyemuError("SYSTEM_BASE", message);
    }
}

constexpr std::uint64_t sector = 512, entry_count = 128, entry_bytes = 128;
// The entry array fills LBA 2 to 33 after the primary header and precedes the backup header.
constexpr std::uint64_t table_sectors = entry_count * entry_bytes / sector;

void put(std::string &bytes, std::size_t at, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes.at(at + i) = static_cast<char>(value >> (i * 8));
    }
}

std::uint32_t crc32(std::string_view data) {
    std::uint32_t value = ~0U;

    for (unsigned char c : data) {
        value ^= c;

        for (unsigned i = 0; i < 8; ++i) {
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320 : 0);
        }
    }

    return ~value;
}

std::string bytes_of(std::string_view hex) {
    std::string result;

    for (std::size_t at = 0; at + 1 < hex.size(); at += 2) {
        const auto digit = [](char c) {
            return static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10);
        };
        result += static_cast<char>(digit(hex[at]) * 16 + digit(hex[at + 1]));
    }

    return result;
}

// The GUIDs of the stock API 28 SDK system disk, in their on-disk byte order: the disk, the Linux
// filesystem data partition type and the partition.
constexpr std::string_view disk_guid = "9befc9867bb521408119501fa92130c6";
constexpr std::string_view type_guid = "af3dc60f838472478e793d69d8477de4";
constexpr std::string_view partition_guid = "b0120ce45bf127409856e06e7ca4c34e";

std::string header(std::uint64_t mine, std::uint64_t alternate, std::uint64_t last_usable,
                   std::uint64_t table, std::uint32_t table_crc) {
    std::string result(sector, '\0');

    result.replace(0, 8, "EFI PART");
    put(result, 8, 0x10000, 4);
    put(result, 12, 92, 4);
    put(result, 24, mine, 8);
    put(result, 32, alternate, 8);
    put(result, 40, 2 + table_sectors, 8);
    put(result, 48, last_usable, 8);
    result.replace(56, 16, bytes_of(disk_guid));
    put(result, 72, table, 8);
    put(result, 80, entry_count, 4);
    put(result, 84, entry_bytes, 4);
    put(result, 88, table_crc, 4);
    put(result, 16, crc32(std::string_view(result).substr(0, 92)), 4);

    return result;
}
} // namespace

std::string write_android_system_disk(const std::filesystem::path &partition,
                                      const std::string &partition_sha256,
                                      const std::filesystem::path &output) {
    need(std::filesystem::is_regular_file(std::filesystem::symlink_status(partition)),
         "regular system base partition required");
    const auto bytes = std::filesystem::file_size(partition);
    need(bytes > 0 && bytes % 4096 == 0 && bytes <= (16ULL << 30) - 2 * android_system_disk_margin,
         "system base partition of whole 4 KiB blocks required");
    need(!std::filesystem::exists(output) && !std::filesystem::is_symlink(output),
         "fresh system disk output required");
    const auto first = android_system_disk_margin / sector, last = first + bytes / sector - 1,
               total = last + 1 + android_system_disk_margin / sector, alternate = total - 1,
               last_usable = alternate - table_sectors - 1;
    std::string entries(entry_count * entry_bytes, '\0');
    entries.replace(0, 16, bytes_of(type_guid));
    entries.replace(16, 16, bytes_of(partition_guid));
    put(entries, 32, first, 8);
    put(entries, 40, last, 8);
    const std::string_view name = "system";

    for (std::size_t at = 0; at < name.size(); ++at) {
        put(entries, 56 + at * 2, static_cast<unsigned char>(name[at]), 2);
    }

    const auto table_crc = crc32(entries);
    std::string lead(android_system_disk_margin, '\0'), tail(android_system_disk_margin, '\0');
    // The protective MBR covers the whole disk after LBA 0 as one partition of type 0xee.
    put(lead, 446 + 1, 0x000200, 3);
    lead[446 + 4] = static_cast<char>(0xee);
    put(lead, 446 + 5, 0xffffff, 3);
    put(lead, 446 + 8, 1, 4);
    put(lead, 446 + 12, std::min<std::uint64_t>(alternate, 0xffffffff), 4);
    lead[510] = 0x55;
    lead[511] = static_cast<char>(0xaa);
    lead.replace(sector, sector, header(1, alternate, last_usable, 2, table_crc));
    lead.replace(2 * sector, entries.size(), entries);
    const auto backup_table = alternate - table_sectors;
    const auto tail_start = (last + 1) * sector;
    tail.replace(backup_table * sector - tail_start, entries.size(), entries);
    tail.replace(alternate * sector - tail_start, sector,
                 header(alternate, 1, last_usable, backup_table, table_crc));
    {
        std::ifstream in(partition, std::ios::binary);
        std::ofstream out(output, std::ios::binary);
        need(bool(in) && bool(out), "system disk open failed");
        out.write(lead.data(), static_cast<std::streamsize>(lead.size()));
        std::array<char, 1 << 20> buffer{};

        while (in) {
            in.read(buffer.data(), buffer.size());
            out.write(buffer.data(), in.gcount());
        }

        need(in.eof() && bool(out), "system disk copy failed");
        out.write(tail.data(), static_cast<std::streamsize>(tail.size()));
        out.close();
        need(bool(out), "system disk write failed");
    }

    need(std::filesystem::file_size(output) == total * sector &&
                 sha256_file_range(output, first * sector, bytes) == partition_sha256,
         "system disk partition differs from the system base");

    return sha256_file(output);
}
} // namespace voyemu

#include "android_system_disk.hpp"
#include "error.hpp"
#include "ext4_fixture.hpp"
#include "ext4_image.hpp"
#include "process.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
using namespace voyemu;

static void check(bool value, const char *message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

static std::uint64_t number(const std::string &bytes, std::size_t at, unsigned width) {
    std::uint64_t value = 0;

    for (unsigned i = 0; i < width; ++i) {
        value |= std::uint64_t(static_cast<unsigned char>(bytes.at(at + i))) << (8 * i);
    }

    return value;
}

static std::uint32_t crc32(const std::string &data) {
    std::uint32_t value = ~0U;

    for (unsigned char c : data) {
        value ^= c;

        for (unsigned i = 0; i < 8; ++i) {
            value = (value >> 1) ^ ((value & 1) ? 0xedb88320 : 0);
        }
    }

    return ~value;
}

static std::string read(const std::filesystem::path &file) {
    std::ifstream in(file, std::ios::binary);

    return {std::istreambuf_iterator<char>(in), {}};
}

static void write(const std::filesystem::path &file, const std::string &bytes) {
    std::ofstream out(file, std::ios::binary);

    out << bytes;
    check(bool(out), "fixture write");
}

static bool rejects(const std::filesystem::path &partition, const std::string &sha,
                    const std::filesystem::path &output) {
    try {
        (void)write_android_system_disk(partition, sha, output);
    } catch (const VoyemuError &error) {
        return error.code() == "SYSTEM_BASE";
    }

    return false;
}

// A header is valid when its CRC covers its 92 bytes and its entry array CRC matches the table.
static void check_header(const std::string &disk, std::uint64_t lba, std::uint64_t alternate,
                         std::uint64_t table) {
    auto header = disk.substr(lba * 512, 92);
    const auto stored = number(header, 16, 4);

    header.replace(16, 4, std::string(4, '\0'));
    check(header.substr(0, 8) == "EFI PART" && crc32(header) == stored, "header CRC");
    check(number(header, 24, 8) == lba && number(header, 32, 8) == alternate &&
                  number(header, 72, 8) == table,
          "header locations");
    check(number(header, 40, 8) == 34 && number(header, 48, 8) == disk.size() / 512 - 34 &&
                  number(header, 80, 4) == 128 && number(header, 84, 4) == 128,
          "stock usable range and entry array");
    check(crc32(disk.substr(table * 512, 128 * 128)) == number(header, 88, 4), "entry array CRC");
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "temporary directory required");
        const auto directory = std::filesystem::path(argv[1]) / "android-system-disk";
        std::filesystem::remove_all(directory);
        std::filesystem::create_directories(directory);
        const auto partition = directory / "system.img";
        const auto filesystem =
                ext4_fixture::build({{"/init.rc", "on init\n"}, {"/system/bin/sh", "shell"}});
        write(partition, filesystem);
        const auto pin = sha256_file(partition);
        const auto output = directory / "disk.img";
        const auto disk_sha = write_android_system_disk(partition, pin, output);
        const auto disk = read(output);
        const std::uint64_t margin = 1 << 20, sectors = disk.size() / 512;

        // The partition sits unchanged between 1 MiB of GPT metadata on each side, as on the
        // stock SDK system disk, and the input stays unchanged.
        check(disk.size() == filesystem.size() + 2 * margin && sha256_bytes(disk) == disk_sha,
              "stock disk extent");
        check(disk.substr(margin, filesystem.size()) == filesystem && sha256_file(partition) == pin,
              "partition bytes unchanged");
        check(static_cast<unsigned char>(disk[450]) == 0xee && number(disk, 454, 4) == 1 &&
                      number(disk, 458, 4) == sectors - 1 && number(disk, 510, 2) == 0xaa55,
              "protective MBR");
        check_header(disk, 1, sectors - 1, 2);
        check_header(disk, sectors - 1, 1, sectors - 33);
        check(disk.substr(2 * 512, 128 * 128) == disk.substr((sectors - 33) * 512, 128 * 128),
              "backup entry array equals primary");
        const auto entry = disk.substr(2 * 512, 128);
        check(number(entry, 32, 8) == 2048 &&
                      number(entry, 40, 8) == 2048 + filesystem.size() / 512 - 1,
              "first partition at 1 MiB");
        check(entry.substr(56, 12) == std::string("s\0y\0s\0t\0e\0m\0", 12) &&
                      disk.substr(2 * 512 + 128, 128) == std::string(128, '\0'),
              "single system partition");

        // The pinned ext4 reader finds the filesystem in the first partition of the disk, as in
        // the stock system disk.
        const auto extracted = directory / "extracted";
        (void)extract_pinned_ext4_files(output, disk_sha, {"/init.rc"}, extracted, 0);
        check(read(extracted / "init.rc") == "on init\n", "filesystem readable in the disk");

        // Equal partitions give equal disks.
        check(write_android_system_disk(partition, pin, directory / "again.img") == disk_sha,
              "deterministic disk");

        check(rejects(partition, pin, output), "existing output rejected");
        check(rejects(partition, std::string(64, '0'), directory / "foreign.img"),
              "foreign partition pin rejected");
        const auto partial = directory / "partial.img";
        write(partial, filesystem + std::string(512, '\0'));
        check(rejects(partial, sha256_file(partial), directory / "partial-disk.img") &&
                      !std::filesystem::exists(directory / "partial-disk.img"),
              "partial 4 KiB block rejected before output");
        std::filesystem::remove_all(directory);
        std::cout << "android_system_disk: passed\n";

        return 0;
    } catch (const std::exception &error) {
        std::cerr << "android_system_disk: " << error.what() << '\n';

        return 1;
    }
}

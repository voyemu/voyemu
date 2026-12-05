#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
namespace voyemu {
// A system-as-root Android base boots from the first partition of its system disk: with the
// SystemAsRoot feature the emulator passes skip_initramfs and root=/dev/vda1 to the kernel. The
// stock SDK system image is such a GPT disk; a machine system base is the bare partition of the
// vehicle. The first partition starts 1 MiB into the disk and 1 MiB follows it, as on the stock
// disk.
inline constexpr std::uint64_t android_system_disk_margin = 1ULL << 20;
// Writes the pinned partition image as the single "system" partition of a fresh GPT disk in the
// stock geometry: protective MBR, primary GPT, the partition bytes unchanged at 1 MiB and the
// backup GPT at the end. The GUIDs are fixed, so equal partitions give equal disks. Returns the
// SHA-256 of the disk. Fails with SYSTEM_BASE when the partition is not a pinned whole number of
// 4 KiB blocks, the output exists or the copy differs from the partition.
std::string write_android_system_disk(const std::filesystem::path &partition,
                                      const std::string &partition_sha256,
                                      const std::filesystem::path &output);
} // namespace voyemu

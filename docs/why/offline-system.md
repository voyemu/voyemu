# Offline system image

## Decision

When the system base lists services to remove, Voyemu edits `/init.rc` in the machine’s copy of `base/system.img` before boot. The `offline-system` e2fs helper applies a manifest to ext4. The launcher reads the file back and checks its contents, mode, owner, group and SELinux label.

## Context

[Preparation](../how/preparation.md#build) boots the Android base image, remounts its system partitions writable with `adb remount`, pushes the files and lets `restorecon` label them. The remount places an overlayfs on a `scratch` partition and changes the vbmeta digest, so the guest has to stop and boot again, and the installation needs further reboots before the cold check. Each boot of the emulator takes minutes.

The system images of the API 30 bases, x86_64 and arm64, hold ext4 filesystems built with the `shared_blocks` feature: identical blocks of different files are stored once and several inodes point to them. The filesystems have no journal, no resize inode and no `flex_bg`, and their last block and inode are nearly used: about 64 MiB and a few dozen inodes are free, while a profile installs hundreds of files and up to about 1 GiB into the system partition. The vendor filesystem has the same features. The system image of the API 28 base is an ordinary ext4 filesystem with a resize inode and enough free space.

## Alternatives

**Unshare and grow.** `e2fsck -E unshare_blocks` copies every shared block for each of its owners and clears the feature, after which any ext4 writer may change the filesystem. It needs free space for all copies, about 66 MiB on arm64 and 126 MiB on x86_64, and the e2fsck engine, which is not part of libext2fs and has no Windows build in e2fsprogs.

**A rebuilt filesystem.** A new ext4 filesystem of the needed size receives a copy of every inode with its attributes. It requires an own copier of all inode kinds, extended attributes and hard links, and the result differs from the base in every block.

**Edit only in the guest.** This requires `adb remount`, a `scratch` partition and extra boots. A service could start before the edit.

## Argument

libext2fs already allocates new blocks only from the free blocks of the bitmap, which never include a shared block. Only freeing is unsafe: a removed or rewritten file may hold blocks that other inodes still use. The helper counts the references to each block over all inodes once and frees a block only when its count reaches zero, so the bitmaps stay exact and `e2fsck` accepts the result. The resize2fs engine grows a filesystem without moving any block as long as its group descriptors fit their blocks, and the helper refuses any other growth. This keeps the base blocks in place and needs neither e2fsck nor a copier. The same helper can write the API 28 image and the vendor filesystem.

restorecon labels a path with the first matching specification of the guest file contexts in libselinux order: the specifications of all files in load order, with those without regular expression characters moved behind the others, are checked from the last one. For `/init.rc`, the launcher preserves the label of the original file.

## Consequences

The helper is built by the [e2fs-helpers workflow](../dev/ci.md#the-e2fs-helpers-workflow). It links `resize2fs.c` and `extent.c` of the same e2fsprogs release without the resize2fs program. The kernel mounts an ext4 filesystem with `shared_blocks` read-only, which matches the read-only system partition of a prepared machine. A filesystem whose growth needs more group descriptor blocks, or whose partition is too small, stops the helper; the logical partition must be enlarged before the filesystem grows. The system partition of an API 30 base ends with its own vbmeta and AVB footer, which the vbmeta chain of the guest reads; an enlarged partition carries both unchanged at its new end, so the vbmeta digest changes only by the flag that turns dm-verity off. Editing `/init.rc` does not replace installation of the remaining system files in the running guest.

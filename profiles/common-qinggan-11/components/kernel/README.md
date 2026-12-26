# Free/Dreamer Android 11 development kernel

Linux 5.4 GKI kernel for the arm64-v8a and x86_64 API 30 emulator bases, with the development CAN transport driver `cis_can_dev` and netlink protocol 21; the model device writes 10-byte CAN frames and longer service datagrams (up to 65536 bytes, `can_datagram.h`). It is a development kernel for a simulated ECU, not an OEM kernel and not a machine acceptance receipt.

## Inputs

`component.json` pins the external inputs and lists the recipe patches and driver files in order; the recipe files themselves carry no pins, `prepare` records their hashes and later steps reject a recipe edited since, and the published Image pin covers them. The source is kernel/common commit `ae78026f427c6692765ce1c2996d0a9cb6e486ef`, the stock API 30 kernel revision; the extracted tree is verified by its Git tree id and a SHA-256 manifest because Gitiles archives embed the request time. The compiler is the stock Android clang 12.0.5 r416183b build 7284624: `clang-members-<host>.json` lists the selected official Git blobs of the host compiler, including modes, symlinks, compiler headers and CFI resources; it is not a complete toolchain archive. GNU make comes from the pinned NDK and is pinned per host. `stock` pins the stock kernel, ramdisk and embedded configuration (`stock-embedded.config`, `stock-embedded-x86_64.config`) of each guest ABI for the module ABI guard; both images carry the same stock kernel release, built from the same commit by the same compiler. The stock kernel of the base given to `prepare` selects the ABI.

Host tools come from `src/app/toolchain.json` (`developerTools.kernelBuild`): GNU sed, GNU gzip, OpenSSL libcrypto and LZ4 built from pinned sources with the pinned Zig (LZ4 compresses the x86_64 boot image), and Android build-tools toybox, xz, bison, flex and m4 for the host. Zig is also the host C compiler. No Homebrew, system compiler or system OpenSSL is used.

CFI, ThinLTO, module versions and SELinux remain enabled, on arm64-v8a also RELR and the compat VDSO. The stock vendor modules stay unchanged; every build checks all imported symbol CRCs and the exact stock release string: 2,594 CRCs of 37 modules on arm64-v8a, 2,830 CRCs of 40 modules on x86_64. A successful build does not prove runtime CFI or machine readiness.

## Build

Supported build hosts are macOS and Linux x86_64 with JDK 25 or newer, the pinned NDK and Zig, and the extracted stock API 30 base of the guest ABI (`kernel-ranchu`, `ramdisk.img`). The workspace must be fresh, on a case-sensitive file system (the source has 13 case-collision groups) and its path must not contain spaces. The build uses about 4.3 GiB, plus about 200 MiB for the compiler subset and 170 MiB for the source archive. Kbuild needs `bash`, `perl`, `bc`, `cpio` and POSIX file utilities from the host.

From the repository root, use a fresh absolute `WORKSPACE` on a case-sensitive volume. Neither path may contain spaces. Set `STOCK_API30_BASE` to the extracted SDK directory containing `kernel-ranchu` and `ramdisk.img` for the desired guest ABI.

```bash
set -eu
: "${WORKSPACE:?}" "${STOCK_API30_BASE:?}"
recipe=profiles/common-qinggan-11/components/kernel
src/prepare/kernel/kernel-tool.sh "$recipe" prepare "$PWD" "$WORKSPACE" "$STOCK_API30_BASE"
src/prepare/kernel/kernel-tool.sh "$recipe" build "$PWD" "$WORKSPACE" 2
src/prepare/kernel/kernel-tool.sh "$recipe" publish "$PWD" "$WORKSPACE"
```

`prepare` refuses existing source and output trees, verifies the stock inputs, applies the netlink reset, host build and OID registry path patches (the last keeps the absolute script path out of a generated source), installs the driver and, for arm64-v8a, reconstructs the 4,977-symbol KMI list from 18 official lists; the x86_64 stock kernel has no KMI lists and does not trim exports. `build` installs missing host tools and compiler blobs, limits make and LLD to 1 to 4 workers and checks the stock security mechanisms after Kconfig. `publish` rejects unlisted config changes, reruns the module ABI guard and writes the content-addressed Image and descriptor. It never edits a profile or claims runtime acceptance.

Local `publish` writes `Image` and `build.json` under `.local/profiles/common/development-kernel/<sha256>/` and `development-kernel.json` in the workspace. It does not publish a release or change pins.

The `kernels` workflow compares two Linux builds byte for byte. The `assets` workflow publishes `Image` in `kernel-qinggan-11-<key8>` for arm64-v8a or `kernel-qinggan-11-x86_64-<key8>` for x86_64. `key8` comes from the build inputs, not the image digest. Machine preparation uses the pinned image; no local kernel build is required. See [CI](../../../../docs/dev/ci.md#the-kernels-workflow).

## Reproducibility and configuration

The build runs with a minimal environment, fixed `KBUILD_BUILD_*` values, `-ffile-prefix-map` for the workspace and the compiler, and the pinned toybox tar and xz for the embedded headers archive. The output directory sits inside the source tree (`out` links to `common/out`) so Kbuild passes relative source paths: ThinLTO names promoted local symbols by a module hash, and absolute paths would reach kallsyms. The KMI list lives in the source tree and the embedded configuration names it relatively. Configuration deviations from the stock embedded config: `CONFIG_CC_CAN_LINK` and `CONFIG_UAPI_HEADER_TEST` are unset because the kernel compiler gets an empty sysroot, so no host links a Linux userland, and on arm64-v8a `CONFIG_UNUSED_KSYMS_WHITELIST` points to the same 4,977 symbols. Protocol 21 requires `CONFIG_CRYPTO_USER=n`, which is already the stock API 30 setting.

Netlink reset purges only kernel-origin datagrams for the socket's multicast group and network namespace and reports `ENETRESET` to receivers. Receiver queue overflow reports `ENOBUFS` through stock netlink unless a receiver suppresses it. Neither a sampled model snapshot nor a built kernel establishes lossless native receive history.

Before admitting a new Image into Android 11 acceptance, check the boot with the unmodified stock modules, enforcing SELinux, `/dev/cis_can_model`, the live CAN daemon and the OEM Binder bridge. Native receiver epochs, loss and overflow errors and terminal watermarks are checked separately. The kernel, daemon and observer of a profile must use the same `can_boundary.h`.

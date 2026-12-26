# Pins

Downloads have a pinned version, URL and SHA-256. Profiles identify OEM files by name and verification data, not by URL. Tools check the SHA-256 before using a file, and a mismatch stops the step. The rule and its reasons are in [pins for external inputs](../why/pins.md).

## Where pins live

| File | What it pins |
| --- | --- |
| `src/app/toolchain.json` | Android SDK parts (command-line tools, Platform Tools, Emulator, Build Tools) and the files of their archives that Voyemu checks or runs directly, such as the Emulator, its e2fsck and its ANGLE and SwiftShader libraries and `android.jar` of the platform archive, NDK with the file list of the archive of each host, the SDK CMake and Ninja that SDKs of earlier launchers hold, the JDK, e2fsprogs (its release tarball and the image helpers of each host built in CI), the QNX guest binaries of each hardware adapter built in CI with the initial native state they are built with, the native Android components of each profile built in CI, the guest Java code of the profiles built in CI, the Java runtime of preparation (its modules, the Temurin jmods of each host and the runtime of each host built in CI), the Java helper of preparation built in CI, the build tools of each host (Zig, CMake, Ninja, JDK, ccache), the 7-Zip of the ZIP packer on Linux, clang-format, clang-tidy, Uncrustify (its release tarball and the executable of each host built in CI), google-java-format, Checkstyle, Error Prone, apktool and smali, the sources of the development kernel build, the release base of kernel images and their pins per recipe and guest ABI (`developmentKernels`), and the QNX engines per host (`qnxEngines`) |
| `src/app/qnx-host.json` | The recipe of the QEMU engine for QNX per host with its patches and extractor, which the qnx-host workflow builds |
| `src/app/dependencies.lock.json` | Native third-party sources compiled into Voyemu, with the SHA-256 of each file |
| `src/prepare/toolchain.json` and `src/prepare/libraries.json` | Java libraries and Android build tool JARs used by preparation |
| `component.json` | Third-party sources of one component: SDL3 and the X11 and Wayland headers of its Linux drivers in `src/app/platform/`, the HTTP client libraries curl, nghttp2 and Mbed TLS in `src/app/api/`, guest components in profiles |
| `profile.json` | The Android system image with the pins of its contents in `android.clean_base` (the file list of the extracted archive, the boot files, the system and vendor images, the logical partitions of an API 30 image and single guest files), inline development kernel pins where the profile does not name a recipe, OEM inputs and their acquisition from firmware archives |
| `profile-qnx.json` | OEM QNX images of a profile |
| `src/app/mirror.json` | The mirror manifest: the upstream URL, SHA-256 and license of every third-party file that the files above pin from the `voyemu-deps` mirror, and the license texts of the mirror release |
| `config/config-upstream-pins.txt` | The URL prefixes of the pins that stay upstream, each with its reason |

The `recipe.companion` section of a profile pins an additional Android SDK system image archive by upstream URL, SHA-256 and exact byte count. It also pins each used image inside the archive by member name, byte count and SHA-256. The profile's original file pins give the size and SHA-256 of every extracted or derived output.

OEM inputs are pinned by name, size and SHA-256 only; their bytes never enter the repository. Files of the repository itself are never pinned. Code reads every pin from its file and never repeats it. Third-party files come from one source, the [mirror](#mirror-of-third-party-files) in `voyemu-deps`, except the [upstream-only pins](#upstream-only-pins).

The system partition of the vehicle that replaces the base system (`android.system_base`) is pinned by the SHA-256 of its content manifest instead of the image bytes, because the images of one partition from the update archive and from the vehicle differ in bytes; see [profiles and machines](../how/profiles-machines.md#profile).

The Passion field catalog `src/app/core/passion_catalog.inc` is generated from an OEM file: `src/app/core/generator/GeneratePassionCatalog.java` reads the SOME/IP service table `H53_SOMEIP_ServiceTable_V6.0.0_OIB_8155_QNX_20240103-142433.json` extracted from `system_la.img` of the Passion profile, checks its SHA-256, which is also the `map_sha256` of a Passion state, and writes the catalog; its Javadoc gives the commands.

During Passion preparation the SOME/IP gateway takes the service ID and the `instance`, `major` and `minor` values from the ELF service descriptors of the pinned OEM clients. These include `usr/bin/ic_service` from `system_la.img`. A retained gateway configuration without a minor version uses zero.

The launcher loads no system library that would need a pin. The root certificate authorities of the host are not pinned either; the launcher reads them at run time, see [Linux x64 as a host](../why/linux-target.md).

## Mirror of third-party files

Every pin of a third-party file names its byte-for-byte copy in the permanent release `mirror-<h>` of `voyemu/voyemu-deps`, where `<h>` is the first hexadecimal digit of the SHA-256 of the file; the assets that Voyemu builds in CI have their own releases. The URL of a mirrored file thus follows from its content alone and never changes, and a change of the manifest changes no other pin. Sixteen releases keep each below the GitHub limit of 1000 assets per release. A mirror asset is named `<sha256>-<file>`: the SHA-256 of the file and the file name of its upstream URL, in which characters other than letters, digits, `.`, `_` and `-` become `_`. The pin keeps the shape `{url, sha256}` and the SHA-256 of the upstream file, and the console names the download by its upstream file name. For a gitiles `?format=TEXT` file the mirror holds the decoded bytes that the pin names, so loaders decode base64 only for gitiles URLs. GitHub refuses empty assets, so the mirror holds no empty file; the loaders create an empty pinned file without a download. The launcher (`deps`, `build` and `export`), the CMake recipes and CI read the same pins, so they all download from the mirror. The shared retries of `src/dev/toolchains/download.cmake` and of the launcher cover the mirror and the upstream-only pins alike.

`src/app/mirror.json` lists each file with its asset `name`, its upstream `url`, its `sha256`, its SPDX `license` and, for a binary under a copyleft license, the `source` where its publisher offers the corresponding source; `licenses` pins the SPDX text of each license that the files use. The [mirror workflow](ci.md#the-mirror-workflow) uploads the files that the releases lack and keeps these texts, a notice and the index of every published file in the release `mirror`. `CheckPins` of the [checks](checks.md#pin-check) fails when an external pin neither names an asset of its mirror release with the SHA-256 of its manifest entry nor starts with a prefix of `config/config-upstream-pins.txt`, and when a manifest entry has no pin.

## Upstream-only pins

These pins stay on their upstream host, so the mirror never copies them. OEM files are never pinned by URL and never mirrored.

| Pins | Reason |
| --- | --- |
| Android SDK packages under `https://dl.google.com/android/repository/`: command-line tools, Platform Tools, Emulator, Build Tools, platform, NDK, the CMake of the SDK and the system images of the profiles | The Android Software Development Kit License Agreement allows copies only for backup and forbids redistributing the SDK or any part of it |
| Kernel source archives of gitiles under `https://android.googlesource.com/kernel/common/+archive/` and `https://android.googlesource.com/kernel/goldfish/+archive/` | Gitiles generates the archive on each request, so its bytes change; the pin is the Git tree and a SHA-256 of the content, which the kernel build checks after extraction |
| The `player-ijk` and `FFmpegMediaMetadataRetriever-native-arm64-v8a` AARs of Maven Central | They hold native IJK and FFmpeg binaries whose exact corresponding source and complete notices are not established, so their components keep `distributionLegalClosure: false`; see [the license notes](../../src/licenses/README.md) |
| Reference photographs on `img2.bitautoimg.com` and `img5.bitautoimg.com` | Copyrighted photographs that the wheel artwork records as provenance; Voyemu never downloads them |

## Updating a dependency

1. Take the latest release of the dependency unless a recorded reason requires another version.
2. Change its version, URL and SHA-256 together in the one file that pins it.
3. For a mirrored third-party file, replace its entry in `src/app/mirror.json` and point the pin at its asset `https://github.com/voyemu/voyemu-deps/releases/download/mirror-<h>/<sha256>-<file>`; the push of the change runs the [mirror workflow](ci.md#the-mirror-workflow), which uploads the new file.
4. Update the files that consume the pin, such as a toolchain file or a recipe, in the same change.
5. Build and run the affected [tests](tests.md) and [checks](checks.md).

The CI workflows install their tools from the same pins, so a pin change takes effect in [CI](ci.md) without editing the workflow.

The Linux executables built in CI, the e2fsprogs image helpers and Uncrustify, take the glibc baseline of the launcher from `src/dev/toolchains/zig-linux-x64.cmake`. A change of that baseline, like a change of the Zig pin, changes their bytes, and the [assets workflow](ci.md#publishing-dependency-assets) rebuilds and pins them.

Every ZIP that Voyemu publishes is packed by the [ZIP packer](ci.md#packing-zip-archives) with the pinned 7-Zip, so a change of that pin changes their bytes as well, and CI rebuilds and pins them.

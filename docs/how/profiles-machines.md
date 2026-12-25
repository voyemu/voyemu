# Profiles and machines

A profile describes one firmware; a machine is what preparation makes from it. Preparation reads the profile, and launch reads only the machine. The reasons are in [profiles as sources, machines as results](../why/profiles-machines.md).

## Profile

A profile is the authoring directory `profiles/<profile>/`. Its name encodes the vehicle line, the Android generation, the firmware language, the firmware date and its version, for example `free-09-chinese-20260106-6.0.3`. `voyemu list` prints the known profile identifiers; the [published profiles](../profiles/index.md) have their own pages.

| File or directory | Content |
| --- | --- |
| `profile.json` | Android system image pin, emulator settings, displays, OEM inputs with SHA-256, recipes, installed files, guest configuration and checks |
| `capture.json` | Which OEM files an import takes from a physical vehicle and how it surveys the link to the cluster |
| `profile-qnx.json` | OEM QNX images, the hardware adapter, storage settings and the OEM inputs taken from another profile; only in profiles with a cluster |
| `components/` | [Components](components.md) of this profile |
| `patches/` | Recipe steps that `profile.json` refers to |
| `files/` | Small own files that preparation installs into the guest |
| `targets/<target>/` | Files used only by a build target, where present |

The `status` field of `profile.json` is `ready` when the multimedia is supported and `incomplete` while the OEM inputs of the profile are still being collected: then `build PROFILE --source=adb` reads them as `capture.json` lists. A profile whose `capture.json` declares the cluster in its `qnx` section, the qconn address of the cluster in the car and the partitions of its images, but which declares no cluster yet, is complete for the multimedia and captures its cluster the same way: `build PROFILE --source=adb` reads the Android files and the cluster images from the car, writes their new SHA-256 into `profile.json` and into a draft `profile-qnx.json` that names neither a hardware adapter nor an owner update, and marks both `incomplete`. The profile keeps building without the cluster until the adapter and the pins are contributed, see [contributing](../../CONTRIBUTING.md). A profile whose cluster has no qconn declares a `survey` section instead; for such a published profile the same command imports the pinned Android originals and records read-only how the multimedia reaches the cluster beside them, changing neither `profile.json` nor `profile-qnx.json`, see [preparation](preparation.md#vehicle-survey). The `status` field of `profile-qnx.json` is `incomplete` while the cluster is experimental. The support of each published profile is listed in [profiles](../profiles/index.md).

The `title` field of `profile.json` names the profile in text for people, for example `Free 7.3.1`. `platform` is `qinggan09` or `qinggan11` for the Android 9 or Android 11 generation of the [Free/Dreamer platform](../GLOSSARY.md), or `passion` for Passion. `board` names the multimedia board: `8155` for Qualcomm SA8155 or `nxp` for NXP i.MX 8QuadMax. Voyemu rejects a published profile without these fields or with another value.

The `features` field of `profile.json` turns on optional functions of the firmware. `original_navi` set to `true` installs the OEM navigation app of the firmware together with the recipes it needs; preparation selects them by this field, not by the profile name. `system_upgrade` lets a rebuild of an existing machine replace only its Android system and keep the user data; the machine keeps each system as a [generation](#android-system-generations). `package_delivery` makes an Android 11 profile deliver its Camera and Navi as packages of the machine, which that rebuild replaces together with the system. `ui_observer_required` makes every Android machine of the profile carry the observer. `ui_observer_root_accessibility` lets the root shell of an Android 11 Free/Dreamer platform profile with a development kernel look up the accessibility service, which the observer needs when ADB runs as root. `measured_disk_reserve` makes preparation reserve the disk space measured for the pinned system image of the profile instead of the larger default.

The `android.system_base` field of `profile.json` makes the system partition of the vehicle the base system of the guest in place of the system image of the Android base. `manifest_sha256` pins the content of that partition by the SHA-256 of its manifest: one line per file, directory or symlink with its type, permission bits, owner, SELinux label, file capability, symlink target, SHA-256 and path. The image from the update archive and the image from the vehicle are therefore the same base although their bytes differ. `removed_services` names the init services of the vehicle that cannot run in the emulator; `build` removes their sections and their `start` commands from `/init.rc` of the base copy. On such a base `build` installs only what the base lacks: an install entry whose files the base already holds with the same content is skipped, and a pinned original that differs from the base file at its target fails the build. Such a profile cannot use a preseeded overlayfs `scratch` partition. `build --source` and `export --source` import the image from the update archive, and `--source=adb` reads the system partition of the vehicle. Reading a block device needs a root adbd, so a vehicle without one switches adbd to root for the read and back afterwards.

The `android.vehicle_services` field of `profile.json` lists init services of the vehicle that live on a partition the machine does not take from the vehicle, such as its vendor partition. Each entry names the `service`, the pinned `original` init file of the vehicle that declares it and the `target` file under `/vendor/etc/init`. `build` writes to the target the triggers that start the service, each with only its `start` command, and the service section with its options; the other commands of those triggers stay out, because they serve other services or vehicle hardware, such as a kernel module that the emulator kernel cannot load. The files the service runs are installed as ordinary install entries.

The `emulator` field of `profile.json` sets the Android emulator of the machine: `port`, `memory`, `gpuMode` and optionally `cores`. `candidatePort` fixes the port of the emulator that preparation boots to build the machine; without it, preparation takes a free port.

`gpuMode` selects the renderer of the emulator: `host` renders on the host GPU, `auto` lets the emulator choose, `software` renders with the default software renderer of the emulator, and `lavapipe`, `swiftshader` and `swangle` render in software on the host with Lavapipe, SwiftShader, or ANGLE on SwiftShader. The machine records the renderer it was prepared with, and `start` runs it with the same one; `build` and `start` reject any other value. A software renderer needs no GPU on the host, so a host without one can prepare and start the machine, but the screens draw and animate much slower than with the host GPU.

## Build targets

A build target prepares one firmware for one guest ABI. Targets share the profile's OEM import. The `targets` field of `profile.json` names each target and declares what differs.

| Field | Meaning |
| --- | --- |
| `guestAbi` | The Android ABI of the guest, `arm64-v8a` or `x86_64` |
| `preparation` | `sdk` for the preparation of the SDK image on its running guest |
| `androidBase` | A pinned Android base in `profiles/common/android-bases/` instead of the `android` base of the profile |
| `developmentKernel` | The [development kernel](components.md#development-kernels) of the target ABI; a target of another ABI than the kernel of the profile declares its own |
| `emulator` | Emulator settings of the target. `memory` gives the size in MiB, `gpuMode` selects the renderer, `acceleration: required` requires hardware acceleration, and `audioOutput` selects whether Android plays through the host audio output. |
| `sdkElfPatch` | A bounded edit to a pinned x86_64 SDK shared library. Preparation verifies the library path, byte size, input SHA-256, exact bytes at each edit and output SHA-256. |
| `recipe` | ABI-specific additions to the shared profile recipe. A target can add native inputs, components, install destinations and pinned companion image entries. The shared `recipe` field of the profile adds patches, files and installations to every target and can pin a modified SDK hook through `carAudio`. |

Declare OEM inputs that `build --source` and `export` must import from the firmware or device in the profile's shared `original` map. A recipe adds to `original` only the companion outputs that `build` derives, so both import the same OEM inputs for every target.

`build` verifies the imported OEM files before downloading a declared companion archive from its pinned source. It extracts the selected files from the verified Android images and derives files from the extracted bytes or imported OEM files. Several transforms can read the same image entry. An output that installs an entry unchanged must have its own entry. Preparation checks every result before publishing the group in the profile's cache. When a cached file no longer matches its pin, `build` discards the group and derives it again. An offline build needs the matching outputs or the pinned archive in the download cache.

`deps` and `build` take the target whose guest ABI is that of the host processor. `--target` selects any declared target, but the pinned Android Emulator boots only a guest of the host processor ABI, see [guests](guests.md). The Passion, Free 7.3.1, Free RC1 and Free 6.11.1 profiles declare the `arm` and `x86` targets. See [selecting a target](preparation.md#build).

The `wheel` field of `profile.json` names the steering-wheel artwork in `assets` and the Android key routes in `androidRoutes`; `provider` set to `com.voyemu.input.wheel` delivers the wheel to Android through that content provider of the profile instead of the routes.

Shared parts live outside the profiles: `profiles/common/` holds common components, icons and steering-wheel artwork, and `profiles/common-qinggan-09/` and `profiles/common-qinggan-11/` hold the development kernel recipes of each Android generation, `profiles/common-passion/` the Passion variant of the `qinggan-11` recipe.

The `fonts` field of `profile.json` names the fonts of the vehicle that the [window](window.md#fonts) draws with: `primary` for all text and `fallback` for the characters the primary font lacks, each with `regular`, `medium` and `bold`. A font is an OEM input of the profile or a file inside an OEM APK, each with its size and SHA-256.

OEM inputs never enter the repository. The user imports them into `.local/profiles/<profile>/`, and the profile records only their names, sizes and SHA-256.

## Shared files

A file under `files`, a step under `patches` and a component under `components` of `profile.json` are paths relative to `files/`, to `patches/` and to the profile directory. Several profiles share one copy instead: the path then names the file in `profiles/common/` or `profiles/common-<platform>/` as `voyemu/profiles/<directory>/<section>/<path>`, where the section is `files`, `patches` or `components` as in the field, for example `"file": "voyemu/profiles/common/files/can-simulator.rc"`. A shared step keeps the directories of its sources next to it. Preparation never looks for a file of the profile in `profiles/common*` by itself. A path that leaves its directory, names another profile or another section, or passes through a symbolic link, and a shared file with another hard link, stop preparation with `PROFILE_PATH`. The shared files that a profile names belong to its source revision, so a change of one during preparation stops it like a change of the profile directory. A prepared machine carries their bytes in its images, as it carries the files of the profile.

## Machine

A machine is a prepared directory under `machines/<name>/`. `voyemu build PROFILE` creates `machines/PROFILE` by default, also for the build target of the host ABI; a target of another ABI creates `machines/PROFILE-TARGET`. `build PROFILE machines/NAME` picks another name. The destination must be a new directory directly inside the installation's `machines/`.

| Path | Content |
| --- | --- |
| `runtime.json` | Machine manifest with profile identity, Android ABI, guest images, boot files and resources with sizes and SHA-256 |
| `profile.json` | The embedded profile resolved for the selected build target |
| `android/` | Android system and vendor images, the kernel, writable user and cache disks, installed packages, and on a profile with `system_upgrade` the [system generations](#android-system-generations) |
| `qnx/` | QNX boot images and the writable QNX disk; only when the cluster is prepared |
| `ui/` | Voyemu logo, OEM boot animations in `ui/startup/`, the fonts of the vehicle in `ui/fonts/`, steering-wheel artwork and button routes |

`runtime.json` appears last, after the guests have booted for verification, so a directory without it is not a machine. Lifecycle commands select a machine by its path, relative or absolute, also outside the installation root, and infer the profile from `runtime.json`.

## Android system generations

A profile with the `system_upgrade` feature keeps the Android system of its machine as one generation per replacement, on Android 9 and Android 11 alike. The machine boots the generation its `runtime.json` names: the system of the first preparation as `android/system.img`, and every replacement as `android/system-versions/<SHA-256>/system.img` with its own QCOW2 overlay beside it. `voyemu build PROFILE MACHINE --force --cluster=off` prepares the Android system of the profile and publishes it as a new generation of the stopped machine, keeping the previous generation and every application disk. Only the generation the manifest names is read, so the previous ones stay on disk as rollback copies and take the space of one system image each.

## Copying and moving a machine

A machine carries everything a launch needs from the profile, so it runs without `profiles/` and moves as one directory. Writable disks inside the machine, the Android QCOW2 layers among them, keep installed applications, files and settings: copy or archive the whole machine directory after a clean stop. Each QCOW2 layer names its raw image relative to the layer, so the copy keeps working in another directory. Session state lives separately in `.local/machines/<name>/` and is recreated when absent; see [local roots](local-roots.md).

In the destination installation, run `voyemu deps` to install the host tools and create the [local QEMU and ANGLE binding](local-roots.md) for the cluster. The host needs a backend compatible with the guest ABI recorded in the machine manifest. If the QNX engine is unavailable on that host, start the machine with `--cluster=off`. `voyemu check MACHINE_PATH` verifies the stored files and launch configuration without starting guests. A machine prepared on [locally built assets](../dev/ci.md#installing-release-assets) is not portable, and `check` rejects it with `ASSET_UNPUBLISHED`.

Give independent copies distinct directory names: session state is keyed by the machine directory name, and each machine has at most one session.

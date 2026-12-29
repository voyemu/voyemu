# Preparation

Preparation turns a [profile](profiles-machines.md) and its OEM inputs into a machine in two commands: `deps` installs pinned tools, and `build --source` imports the OEM inputs and prepares the machine in one step. Each step checks the [pins](../why/pins.md) of what it uses and stops on a mismatch.

```sh
./voyemu deps free-09-chinese-20260106-6.0.3
./voyemu build free-09-chinese-20260106-6.0.3 --source=path/to/update.zip
```

Run the launcher from the installation root; on Windows the launcher is `voyemu.exe`. The installation root holds the launcher and `profiles/`; the default preparation path needs no `src/`, see [release](../dev/release.md#project-files). The launcher comes from a release archive or is built from source in the project root, see [build](../dev/build.md). Preparation of a QNX machine needs a launcher built with the graphics worker; the release archives have it.

A file or directory path in an option, such as `--source=update.zip`, may be relative to the current directory or start with `~/` for the home directory; symbolic links in it are followed. Voyemu turns such a path into an absolute one before use.

A guest whose ABI is that of the host processor runs with hardware acceleration. For a [build target](profiles-machines.md#build-targets) that requires it, the pinned emulator confirms the acceleration before `build` and `start` boot the guest; without it they stop with `ANDROID_ACCELERATION`. For host GPU rendering, use a hardware-accelerated graphical session with access to the GPU render device; a host without a GPU prepares and starts a machine whose renderer is `guest`, see [the renderer](profiles-machines.md#profile).

## deps

`deps [PROFILE [--target=TARGET]]` installs the pinned host tools into `.local/toolchains/`: the Android Emulator, Platform Tools, Build Tools and the QEMU engine for QNX. It installs no NDK and no CMake, because the native components and the QNX engine come prebuilt from CI. An SDK that an earlier launcher installed with the NDK or the SDK CMake keeps them: `deps` verifies them with the rest of the SDK against the pins its receipt `native-deps.json` names, and a new SDK, after `.local/toolchains/native-sdk/` is deleted, holds neither. An SDK whose receipt names other pins, for example after a launcher update, is installed again from the current pins and replaces the earlier one when the new one is complete. With a profile it also prepares that profile's Android base when the profile needs one. `deps` also installs the Android platform JARs and the Java tools of preparation, which CI builds and publishes: a minimal Java runtime of the host, the Java helper and the guest Java code and component resources of the profiles, see [CI](../dev/ci.md). No JDK is needed; [Java preparation](../why/java-preparation.md) explains why. The pinned assets are used even in a source checkout, and preparation compiles nothing. An unpublished asset stops preparation with `ASSET_MISSING` of the [asset installer](../dev/ci.md#installing-release-assets), see [Java helper CI](../dev/ci.md#the-java-helper-asset) and [android-java CI](../dev/ci.md#the-android-java-asset).

If `native-sdk/ndk/` contains an NDK installed separately from the SDK receipt, `deps` accepts only the pinned version for this host. It checks all files and relative aliases against the inventory of the official archive without adding them to the SDK receipt or using the NDK for preparation. A different version, an incomplete inventory or a changed alias stops verification. Automatic SDK replacement does not remove a separately installed NDK.

Downloads go over HTTPS through the curl and Mbed TLS built into the launcher, the same on every host; see [Linux x64 as a host](../why/linux-target.md). They trust the root certificate authorities of the host: the ROOT certificate store on Windows, the system, admin and user trust settings on macOS, and the CA bundle of the distribution on Linux, such as `/etc/ssl/certs/ca-certificates.crt`. A host without them stops downloads with `DOWNLOAD_TRUST`. A proxy comes from the `https_proxy`, `all_proxy` and `no_proxy` environment variables on every host, not from the proxy settings of the system. APKs are signed by the [Java helper](../why/java-preparation.md). When a server answers HTTP 429 or a server error from 500, such as the HTTP 618 of busy GitHub release downloads, Voyemu repeats the request after its `Retry-After` delay (at most five minutes) or after a backoff from 2 to 64 seconds, up to seven attempts; files already downloaded stay in the cache, so a repeated command continues where it stopped.

On stderr each command names every download with its size and source host, shows the bytes received, percent, rate and remaining time, and reports each extraction and each step that was already installed. A terminal shows one status line updated in place; other output gets a status line at each further 10% or after 30 seconds without one. An empty line separates each download and each step, and sizes, rates and times follow the language of the command output. A transfer fails after 60 seconds without a received byte, however long it runs in all. A failed download says whether the host could not be reached, the transfer stalled, the server answered an HTTP status or the file differs from its pin; `--offline` without a cached file names that file. `deps`, `build` and `export` need the size of each download or extraction plus 2 GiB free on the volume of the installation root, and `build` keeps 20 GiB free for machine preparation. When space is short, the error names the free and required space in whole GiB, how much to free and the installation root, which can also move to another disk, see [installation root](../dev/release.md#installation-root).

`build` checks the cold boot of each prepared guest without a time limit: it waits for the first cluster frame and for the Android boot, reports the elapsed time once a minute and stops with an error when the guest process exits.

After Android reboots during preparation, `build` gives a HOME activity specified by the profile up to 60 seconds to appear in the package's HOME activity list and to resolve as the exact target of Android's HOME intent. Both checks share this deadline.

The records of each command, including those of the cold boot check, go to its [command log](logs.md#command-log), whose path a failed or interrupted command prints; `--verbose` also shows them on stderr.

`deps` installs the QNX engine from its pinned CI-built asset, see [the qnx-host workflow](../dev/ci.md#the-qnx-host-workflow); the launcher never builds the engine, so no compiler or Python is needed. The engine is installed by the same [asset installer](../dev/ci.md#installing-release-assets) as the other assets. While its `qnxEngines` pin is pending, `deps` reports the engine unavailable with `QNX_HOST_ASSET_MISSING`, and while its asset is not published, with `ASSET_MISSING`; machines then run without the cluster. Developers build an unpublished engine with the recipe of the workflow and list it among the [local assets](../dev/ci.md#installing-release-assets) like any other asset. An installed engine of the same recipe and asset is reused. On Windows `build` formats the cache image of a machine with `mke2fs.exe` and `mke2fs.conf` of Platform Tools, and the prepared machine carries the formatted `cache.img`.

## --source

Both `build` and `export` take the OEM inputs from one explicit `--source`; without it a command stops before any work, and nothing falls back to the environment, a cache or another profile.

| Form | Effect |
| --- | --- |
| `--source=FILE` | Imports the pinned firmware archive from a local path |
| `--source=DIR` | `build` only: reads a kit in place from the profile directory or its library root. See [export](#export) for the layout |
| `--source=adb` | Reads the device from a physical vehicle over authorized ADB; with several connected vehicles the error lists each one with its exact `--source` |
| `--source=SERIAL` | Reads that device of a physical vehicle over authorized ADB; a serial that names no authorized device is an error that lists the connected ones |
| `--source=IP:PORT` | Connects the network address of a vehicle over ADB and reads it |

Use `./` to make a local path explicit, for example `--source=./kit`. If no file or directory named `kit` exists, `--source=kit` can select an ADB serial instead. Names ending in `.zip` or `.tgz` stay local.

The launcher checks imported files against the profile pins. Each [profile page](../profiles/index.md) names the firmware archive. Vehicle import uses the pinned SDK `adb`. The Java helper and runtime installed by `deps` handle [vehicle capture](profiles-machines.md#profile) without a JDK. Only the QNX capture path reads images over qconn via Android’s `nc`. A `qnx` section in `capture.json` alone does not make a regular ADB import fetch cluster images.

`--source=FILE` takes a firmware archive. In contrast, `build --source=DIR` reads an [exported kit](#export) of extracted files. The table gives examples, not a packing list. `fetch.json` lists the files relative to `payload/`.

| Firmware | Examples under `ROOT/PROFILE/payload/` |
| --- | --- |
| Free 6.0.3, 6.11.1 and 7.3.1 | `originals/Launcher.apk`, `qnx/ifs2_la.img` |
| Free NXP RC45 | `originals/launcher.apk`, `originals/bin/busybox` |
| Free Sport+ RC7.1, RC13.1 and RC1 | `originals/Launcher.apk`, `qnx/hyp_la.img` |

[Passion](../profiles/passion-11-russian-20260403-2.1.4.80.md) limitation: preparation with `--source` still needs verification with the published Java helper for both targets.

Allow space for intermediate files on the installation volume. On exit, `build` and `export` try to remove only their own temporary imports. Earlier imports and the exported kit remain.

For profiles with build targets, `deps PROFILE` and `build PROFILE` default to the target matching the host ABI. Both accept `--target=TARGET` to select another declared target. Without a profile, `deps` selects no target.

On stderr the import names the archive and its size and shows the bytes of the archive check, of each Android image it unpacks and of the QNX images, the number of files extracted from each image and the time the import took. A missing file or an archive of another size names the expected update and, when the size matches the update of another profile, that profile.

Only one vehicle capture can run for a profile at a time. The helper locks `.local/profiles/PROFILE.capture.lock` until it exits. The file stays in place: do not delete it to retry after an interruption. A directory or symbolic link at that path stops capture without replacing it.

### Vehicle survey

The `survey` section of `capture.json` declares what a read-only survey records about the link between the multimedia and the cluster of a car whose cluster images are not readable over qconn. For a published profile, `build PROFILE --source=adb` and `export PROFILE --source=adb` import the pinned Android originals as usual and record the survey beside them; they change neither `profile.json` nor `profile-qnx.json`, so a survey leaves a published profile unchanged. Each entry selects a read-only probe: `commands` names fixed commands (`properties`, `processes`, `services`, `ip-address`, `ip-rule`, `ip-route`, `ip-neighbour`, `kernel-log`), `files` and `listings` name files and directories under `/proc`, `/sys`, `/dev` and the Android partitions, `trees` names directories that are pulled whole, such as the device tree, `endpoints` names cluster addresses and TCP ports that the car connects to through the `nc` of the `netcat` binary without sending data, and `packages` names directories whose files with a given name prefix are pulled, such as cluster update packages and the cluster APKs kept only for research. A probe that fails on the car is recorded with its exit code and error output and does not stop the survey. The survey writes the outputs and `survey.json` with the exit code and SHA-256 of each probe to `.local/profiles/PROFILE/survey-TOKEN/` and the pulled files with their SHA-256 to `.local/profiles/PROFILE/cluster/`. A survey records only what the car exposes for later cluster research; it adds no cluster to the machine.

## fetch

The `fetch` command is removed: whatever its arguments, it only names its replacement and imports nothing. The OEM inputs of the profile come from the explicit `--source` of `build` and `export`, and the retained inputs of earlier imports stay in place.

## export

`export PROFILE --source=SOURCE --output=ROOT` creates `ROOT/PROFILE` from a firmware archive or vehicle, not from a machine or kit. `ROOT` must already exist and `ROOT/PROFILE` must not. The kit contains the Android originals and, if `profile-qnx.json` exists, all its QNX originals, even for an incomplete cluster. Missing files stop the export.

For a segmented update (`pinned-zip-zero-base-zstd-segments`) with an authoring profile, `fetch.json` also records `recipe_sha256` for the JSON values of `profile.json` and `profile-qnx.json` together. Export rechecks both before publishing the kit. The digest records provenance; import checks the pinned files, not this field.

```
ROOT/PROFILE/fetch.json
ROOT/PROFILE/payload/originals/...
ROOT/PROFILE/payload/qnx/...
```

## build

`build PROFILE [MACHINE_PATH] --source=SOURCE [--target=TARGET]` prepares a new machine, `machines/PROFILE` by default; the required `--source` names the OEM inputs, see [--source](#--source). It applies [components and recipes](components.md), builds the guest images, boots the guests for verification and writes `runtime.json` last. A failed verification boot of QNX ends the QEMU and graphics processes that `build` started and removes their RAM and image copies.

An explicit destination must be an immediate child of this installation's `machines/`: `machines/NAME` or its absolute path. Neither `machines` nor the destination may be a symbolic link.

For a profile with [build targets](profiles-machines.md#build-targets), `build` selects the target before preparing any inputs and prints the target, Android ABI and machine path. By default it takes the only target whose guest ABI is that of the host processor; `--target=TARGET` selects any declared target and warns that a guest of another ABI runs in software translation. A missing, ambiguous or undeclared target stops preparation with `PROFILE_TARGET` and lists the targets of the profile. The default output is `machines/PROFILE` for the target of the host ABI and `machines/PROFILE-TARGET` for another one; an explicit path takes precedence.

On stderr `build` first names the machine, its subsystems and the free space it needs; without hardware acceleration of the cluster, as under TCG on Windows and Linux, one more line warns that the cold boot of the cluster can take hours. Each phase follows in its own block: the check of tools and OEM inputs, the QNX image build, the cold boot of the cluster, the Android preparation with the number of components, the cold boot of Android, the bytes of the system image and of the machine assembly, and the space freed by removing temporary files. Lines that a phase reports, such as downloads and checks, appear indented below it, and a phase ends with the time it took. The summary names the machine and the time of the whole build and ends with the command that starts it, `voyemu start MACHINE_PATH`. With `--verbose`, stderr also shows [command log records](logs.md).

The QNX guest images take CI-built binaries: `build` downloads them by their pins, checks that the OEM libraries of the profile export everything they import and, for Free 6.0.3, writes the OEM startup script and `sysmgrtool` into the section the front library reserves for them, as data and without a compiler. See [the qnx-guest workflow](../dev/ci.md#the-qnx-guest-workflow).

The QNX guest shell scripts are installed without comments, indentation, trailing blanks and blank lines, so that each fits the OEM file it replaces; the scripts in the repository keep them. Preparation refuses a guest script with a here-document (`<<`).

For native Android components built by CI, `build` downloads the pinned artifacts and hands them to the Java helper. These components need no local NDK. A library that imports from libraries of the Android image, such as the multi-display library, links with those imports undefined, and `build` checks that the libraries of the image export them. See [the android-native workflow](../dev/ci.md#the-android-native-workflow).

The QNX host image keeps the OEM bytes of every unchanged 64 KiB block of its boot stream; Voyemu packs the changed blocks itself and, on Free 6.0.3, sizes them so that the startup accepts the stream. See [own LZO1X packer](../why/lzo-packer.md).

`--cluster=on|off` and `--multimedia=on|off` select the subsystems. By default, `build` prepares multimedia and includes the cluster if the profile declares it and the host has a QNX engine pin. Use `--cluster=on` to require the cluster. `--cluster=off --multimedia=on` prepares only the multimedia, and a cluster-only build is rejected before preparation. For profiles that support it, `--force --cluster=off` updates the Android system of an existing stopped machine and keeps the writable disks and an existing cluster. A system-only upgrade requires `system_upgrade` and is unavailable with `original_navi`; the machine keeps the replaced system as a [generation](profiles-machines.md#android-system-generations), so the previous one stays on disk and no application disk changes.

For normal use of an existing machine, run `voyemu start MACHINE_PATH`. For Free 6.11.1 and 7.3.1 with OEM Navi (`original_navi: true`), changes to `userdata` require a new machine: `voyemu build PROFILE machines/free-new --source=SOURCE`. Choose an unused name and keep the previous machine. `--force` keeps the old `userdata` disk and cannot apply these changes.

When preparing both subsystems of Free 7.3.1, `build` can reuse verified QNX files. Supply the receipt with `--reuse-qnx FILE` and its digest with `--reuse-qnx-sha256 SHA256`. The optional `--reuse-qnx-source PATH` selects another directory of files with the same pins; it does not replace the receipt.

Without `--force` `build` refuses an existing machine before any work and suggests starting it or choosing a new destination; `--force` needs an existing machine. Preparation checks free space before each storage-heavy stage; tools, OEM inputs, intermediate files and writable disks need far more space than the firmware archive alone.

Every build target prepares its guest the same way: `build` boots the unchanged image of the Android base, remounts its system partitions writable with `adb remount`, which places an overlayfs on the `scratch` partition, installs the files and lets `restorecon` label them inside the guest. The first-stage mount of some bases, such as API 30 x86_64, verifies the vbmeta chain of the system image against the boot parameters. The first remount turns dm-verity off in the top vbmeta and so changes its digest; `build` stops the guest, computes the SHA-256 of the vbmeta chain of the system image and writes the boot parameters of the machine, the `VerifiedBootParams.textproto` of the base with that digest, before the guest boots again. The image and ramdisk of the base stay unchanged. The machine carries these parameters, and `check` and `start` compare their digest with the vbmeta chain of the system image of the machine. dm-verity stays off, so the guest reports the verified boot state `orange`, while the vehicle boots with `green`. A system-only update keeps the boot parameters and requires the new image to match their vbmeta digest.

An x86_64 guest runs the ARM code of the firmware through the Native Bridge of its Android base. The base names a descriptor in `profiles/common/native-bridges/`, which pins an SDK image that carries the translator, each file it donates and the properties that turn the translator on. `build` downloads that image once, extracts the donated files into `.local/profiles/common/native-bridge/`, installs them after the first remount and sets the properties in the property files of the base. A file whose source is ARM code stays that of the base when the base file is code of the guest processor, such as a vendor shell that runs before the Native Bridge starts. A system APK that extracts its native libraries gets those of the ABIs of the guest.

The SELinux policy of a machine is that of the vehicle. The profile imports the SELinux files of the system and vendor images of the firmware, on Android 11 also those of system_ext and product, and `build` installs them unchanged; a base that already carries the same files keeps them. What the emulator and Voyemu add goes into a separate ODM layer in `/odm/etc/selinux`, on Android 9 in `/vendor/odm/etc/selinux`: the policy and file and property contexts of the vendor partition of the base, the `mac_permissions` with the signers of the base, and the Voyemu parts in `profiles/common/selinux/` that the profile names in `android.selinux_layer.additions`. The Android 9 init reads no ODM property contexts, so there the layer appends its property contexts to the `vendor_property_contexts` of the vehicle instead. The Android 9 base of the emulator is a userdebug build, and the user policy of the vehicle denies the framework the userdebug paths, such as the verbose Wi-Fi HAL logging; the Android 9 profiles therefore set `ro.build.type=user` in `configure.bootProperties`, as in the vehicle. `adb root` depends on `ro.debuggable` and keeps working. File context keys of the vehicle for devices that the guest uses in other roles, such as its virtual disks, are listed in `android.selinux_layer.exclude_file_contexts` and keep the labels of the base. `build` compiles the precompiled policy in the guest with the `secilc` of the base, puts the hash files of the vehicle policy next to it so that init loads it, labels the system partitions once with `restorecon` and checks that the guest runs Enforcing. The cold check of a new machine confirms that its guest boots Enforcing; it compares the SELinux files with their recorded SHA-256 in a short Permissive window, since the policy of the vehicle lets neither the root shell nor the `shell` user read all of them, then restores Enforcing and confirms it with `getenforce`. Root directories of the vehicle that the base lacks, such as `/private/configs/token`, get the label that the vehicle file contexts give them; on Android 11 preparation creates them in the system image before the first boot. The root shell of `adb root` runs in the `su` domain; the `root-shell` part and the parts of the features that use it add explicit `su` rules, because the user policy of the Free/Dreamer platform has no `su` rules. Preparation switches the guest to Permissive only while it installs data and packages, sets the wallpaper and writes settings, then restores Enforcing and confirms it with `getenforce`; it stops with an error if the restore cannot be confirmed. A build target with a different SDK base keeps the SELinux layer of the profile.

Profiles using `qg-runtime` keep emulated NVRAM in `/data/user_de/0/com.voyemu/nvram` inside the guest. The first caller atomically creates it from the read-only `/system/etc/nvram` seed; later calls from OEM processes share the same file, which survives a cold boot in the machine's writable Android disk.

## Offline preparation

`--offline` disables dependency downloads and vehicle imports. `build` requires `--source` with a local archive or kit; `export` requires a local archive.

If Java preparation tools or `android-java` assets are unavailable but the other steps succeed, `deps --offline` can exit with code `0` and a warning. The internal result then has `preparation_tools_ready=false`. This exception does not waive a required Android base or integrity checks. Exit code `0` does not guarantee that `build` can finish offline. Successful preparation does not prove that every OEM application works.

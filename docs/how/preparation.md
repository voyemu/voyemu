# Preparation

Preparation turns a [profile](profiles-machines.md) and its OEM inputs into a machine in three commands: `deps` installs pinned tools, `fetch` imports and verifies OEM inputs, and `build` prepares the machine. Each step checks the [pins](../why/pins.md) of what it uses and stops on a mismatch.

```sh
./voyemu deps free-09-chinese-20260106-6.0.3
./voyemu fetch free-09-chinese-20260106-6.0.3 --source=path/to/update.zip
./voyemu build free-09-chinese-20260106-6.0.3
```

Run the launcher from the installation root; on Windows the launcher is `voyemu.exe`. The installation root holds the launcher and `profiles/`; the default preparation path needs no `src/`, see [release](../dev/release.md#project-files). The launcher comes from a release archive or is built from source in the project root, see [build](../dev/build.md). Preparation of a QNX machine needs a launcher built with the graphics worker; the release archives have it.

A file or directory path in an option, such as `--source=update.zip`, may be relative to the current directory or start with `~/` for the home directory; symbolic links in it are followed. Voyemu turns such a path into an absolute one before use.

A guest whose ABI is that of the host processor runs with hardware acceleration. For a [build target](profiles-machines.md#build-targets) that requires it, the pinned emulator confirms the acceleration before `build` and `start` boot the guest; without it they stop with `ANDROID_ACCELERATION`. For host GPU rendering, use a hardware-accelerated graphical session with access to the GPU render device; a host without a GPU prepares and starts a machine whose renderer is `guest`, see [the renderer](profiles-machines.md#profile).

## deps

`deps [PROFILE]` installs the pinned host tools into `.local/toolchains/`: the Android Emulator, Platform Tools, Build Tools and the QEMU engine for QNX. It installs no NDK and no CMake, because the native components and the QNX engine come prebuilt from CI. An SDK that an earlier launcher installed with the NDK or the SDK CMake keeps them: `deps` verifies them with the rest of the SDK against the pins its receipt `native-deps.json` names, and a new SDK, after `.local/toolchains/native-sdk/` is deleted, holds neither. With a profile it also prepares that profile's Android base when the profile needs one. `deps` also installs the Android platform JARs and the Java tools of preparation, which CI builds and publishes: a minimal Java runtime of the host, the Java helper and the guest Java code and component resources of the profiles, see [CI](../dev/ci.md). No JDK is needed; [Java preparation](../why/java-preparation.md) explains why. The pinned assets are used even in a source checkout, and preparation compiles nothing. An unpublished asset stops preparation with `ASSET_MISSING` of the [asset installer](../dev/ci.md#installing-release-assets), see [Java helper CI](../dev/ci.md#the-java-helper-workflow) and [android-java CI](../dev/ci.md#the-android-java-workflow).

Downloads go over HTTPS through the curl and Mbed TLS built into the launcher, the same on every host; see [Linux x64 as a host](../why/linux-target.md). They trust the root certificate authorities of the host: the ROOT certificate store on Windows, the system, admin and user trust settings on macOS, and the CA bundle of the distribution on Linux, such as `/etc/ssl/certs/ca-certificates.crt`. A host without them stops downloads with `DOWNLOAD_TRUST`. A proxy comes from the `https_proxy`, `all_proxy` and `no_proxy` environment variables on every host, not from the proxy settings of the system. APKs are signed by the [Java helper](../why/java-preparation.md). When a server answers HTTP 429 or a server error from 500, such as the HTTP 618 of busy GitHub release downloads, Voyemu repeats the request after its `Retry-After` delay (at most five minutes) or after a backoff from 2 to 64 seconds, up to seven attempts; files already downloaded stay in the cache, so a repeated command continues where it stopped.

On stderr each command names every download with its size and source host, shows the bytes received, percent, rate and remaining time, and reports each extraction and each step that was already installed. A terminal shows one status line updated in place; other output gets a status line at each further 10% or after 30 seconds without one. An empty line separates each download and each step, and sizes, rates and times follow the language of the command output. A transfer fails after 60 seconds without a received byte, however long it runs in all. A failed download says whether the host could not be reached, the transfer stalled, the server answered an HTTP status or the file differs from its pin; `--offline` without a cached file names that file. `deps` and `fetch` need the size of each download or extraction plus 2 GiB free on the volume of the installation root, and `build` keeps 20 GiB free for machine preparation. When space is short, the error names the free and required space in whole GiB, how much to free and the installation root, which can also move to another disk, see [installation root](../dev/release.md#installation-root).

`build` checks the cold boot of each prepared guest without a time limit: it waits for the first cluster frame and for the Android boot, reports the elapsed time once a minute and stops with an error when the guest process exits.

After Android reboots during preparation, `build` gives a HOME activity specified by the profile up to 60 seconds to appear in the package's HOME activity list and to resolve as the exact target of Android's HOME intent. Both checks share this deadline.

The records of each command, including those of the cold boot check, go to its [command log](logs.md#command-log), whose path a failed or interrupted command prints; `--verbose` also shows them on stderr.

`deps` installs the QNX engine from its pinned CI-built asset, see [the qnx-host workflow](../dev/ci.md#the-qnx-host-workflow); the launcher never builds the engine, so no compiler or Python is needed. The engine is installed by the same [asset installer](../dev/ci.md#installing-release-assets) as the other assets. While its `qnxEngines` pin is pending, `deps` reports the engine unavailable with `QNX_HOST_ASSET_MISSING`, and while its asset is not published, with `ASSET_MISSING`; machines then run without the cluster. Developers build an unpublished engine with the recipe of the workflow and supply it through `VOYEMU_LOCAL_ASSETS` like any other asset. An installed engine of the same recipe and asset is reused. On Windows `build` formats the cache image of a machine with `mke2fs.exe` and `mke2fs.conf` of Platform Tools, and the prepared machine carries the formatted `cache.img`.

## fetch

`fetch PROFILE` imports or verifies the OEM inputs of a profile in `.local/profiles/<profile>/`.

| Form | Effect |
| --- | --- |
| `fetch PROFILE` | Verifies the inputs already retained for the profile |
| `fetch PROFILE --source=FILE` | Imports a pinned firmware archive from a local path |
| `fetch PROFILE --source=DIR` | Imports pinned files from an unpacked firmware update |
| `fetch PROFILE --source=adb --serial SERIAL` | Reads the Android files declared in `original` of `profile.json` from a physical vehicle over authorized ADB; a profile with `status` `incomplete`, or one whose `capture.json` declares a cluster that the profile does not declare yet, reads them and the cluster images by `capture.json`; a profile whose `capture.json` declares a survey also records it read-only beside the imported originals |

The archive and the files are checked against the sizes and SHA-256 in the profile before anything is published. Each [profile page](../profiles/index.md) names its input route and OEM file names. The launcher imports an archive itself, and an import from a vehicle uses the pinned SDK `adb`; a capture by `capture.json` runs on the Java runtime and Java helper that `deps` installs from their release assets, so an installed release captures without a source checkout or JDK. The cluster images are read over qconn through `nc` of the Android system of the car.

Pass the directory with the layout below and keep the exact names of its files and subdirectories. The path can be on a mounted filesystem, such as a readable SSHFS mount. Voyemu reads the recipe's exact members and verifies the size and SHA-256 of each before retaining any originals. Extra files are ignored and links in selected paths are rejected. With `--source=FILE`, Voyemu verifies the size and SHA-256 of the whole archive.

| Firmware input | Files expected under DIR |
| --- | --- |
| Free 6.0.3, 6.11.1 and 7.3.1 | The pinned patch fragments and raw images at their original paths under `android/` and `qnx/` |
| Free NXP | The pinned `system_raw.img0`, `system_raw.img1`, `resource.img` and `vendor_raw.img` under `factory_image/` |
| Free RC1 | The pinned `system.img`, `vendor.img` and, where declared, `vbmeta.img` from the snapshot |
| Passion | The pinned inner TGZ at the top level of the extracted ZIP, or the `otaPack` directory extracted from that TGZ |

Allow space for intermediate images on the Voyemu volume. When the directory supplies the inner TGZ, Voyemu also stages that archive. With an extracted `otaPack`, the receipt records the digest of the verified member pins. Verification of the ZIP or TGZ itself requires the corresponding archive file.

For a profile with build targets, `fetch` imports the shared OEM inputs once. `deps PROFILE` uses the default target of the current host, and `build` ensures the dependencies of its selected target.

On stderr `fetch` names the archive and its size and shows the bytes of the archive check, of each Android image it unpacks and of the QNX images, the number of files extracted from each image and the time the import took. A repeated `fetch` checks the archive and the retained originals and reports them as already imported. A missing file or an archive of another size names the expected update and, when the size matches the update of another profile, that profile. The summary ends with the next command, `voyemu build PROFILE`.

### Vehicle survey

The `survey` section of `capture.json` declares what a read-only survey records about the link between the multimedia and the cluster of a car whose cluster images are not readable over qconn. For a published profile, `fetch PROFILE --source=adb --serial SERIAL` imports the pinned Android originals as usual and records the survey beside them; it changes neither `profile.json` nor `profile-qnx.json`, so a survey leaves a published profile unchanged. Each entry selects a read-only probe: `commands` names fixed commands (`properties`, `processes`, `services`, `ip-address`, `ip-rule`, `ip-route`, `ip-neighbour`, `kernel-log`), `files` and `listings` name files and directories under `/proc`, `/sys`, `/dev` and the Android partitions, `trees` names directories that are pulled whole, such as the device tree, `endpoints` names cluster addresses and TCP ports that the car connects to through the `nc` of the `netcat` binary without sending data, and `packages` names directories whose files with a given name prefix are pulled, such as cluster update packages and the cluster APKs kept only for research. A probe that fails on the car is recorded with its exit code and error output and does not stop the survey. The survey writes the outputs and `survey.json` with the exit code and SHA-256 of each probe to `.local/profiles/PROFILE/survey-TOKEN/` and the pulled files with their SHA-256 to `.local/profiles/PROFILE/cluster/`. A survey records only what the car exposes for later cluster research; it adds no cluster to the machine.

## build

`build PROFILE [MACHINE_PATH]` prepares a new machine, `machines/PROFILE` by default. It applies [components and recipes](components.md), builds the guest images, boots the guests for verification and writes `runtime.json` last. A failed verification boot of QNX ends the QEMU and graphics processes that `build` started and removes their RAM and image copies.

For a profile with [build targets](profiles-machines.md#build-targets), `build` selects the target before preparing any inputs and prints the target, Android ABI and machine path. By default it takes the only target whose guest ABI is that of the host processor; `--target=TARGET` selects any declared target and warns that a guest of another ABI runs in software translation. A missing, ambiguous or undeclared target stops preparation with `PROFILE_TARGET` and lists the targets of the profile. The default output is `machines/PROFILE` for the target of the host ABI and `machines/PROFILE-TARGET` for another one; an explicit path takes precedence.

On stderr `build` first names the machine, its subsystems and the free space it needs; without hardware acceleration of the cluster, as under TCG on Windows and Linux, one more line warns that the cold boot of the cluster can take hours. Each phase follows in its own block: the check of tools and OEM inputs, the QNX image build, the cold boot of the cluster, the Android preparation with the number of components, the cold boot of Android, the bytes of the system image and of the machine assembly, and the space freed by removing temporary files. Lines that a phase reports, such as downloads and checks, appear indented below it, and a phase ends with the time it took. The summary names the machine and the time of the whole build and ends with the command that starts it, `voyemu start MACHINE_PATH`; with `--verbose` it also names its `runtime.json`.

The QNX guest images take CI-built binaries: `build` downloads them by their pins, checks that the OEM libraries of the profile export everything they import and, for Free 6.0.3, writes the OEM startup script and `sysmgrtool` into the section the front library reserves for them, as data and without a compiler. See [the qnx-guest workflow](../dev/ci.md#the-qnx-guest-workflow).

The QNX guest shell scripts are installed without comments, indentation, trailing blanks and blank lines, so that each fits the OEM file it replaces; the scripts in the repository keep them. Preparation refuses a guest script with a here-document (`<<`).

For native Android components built by CI, `build` downloads the pinned artifacts and hands them to the Java helper. These components need no local NDK. A library that imports from libraries of the Android image, such as the multi-display library, links with those imports undefined, and `build` checks that the libraries of the image export them. See [the android-native workflow](../dev/ci.md#the-android-native-workflow).

The QNX host image keeps the OEM bytes of every unchanged 64 KiB block of its boot stream; Voyemu packs the changed blocks itself and, on Free 6.0.3, sizes them so that the startup accepts the stream. See [own LZO1X packer](../why/lzo-packer.md).

`--cluster=on|off` and `--multimedia=on|off` select the subsystems; both are on by default, and a profile without `profile-qnx.json`, or with the draft of a capture that names neither a hardware adapter nor an owner update, builds only the multimedia. `--cluster=off --multimedia=on` prepares only the multimedia, and a cluster-only build is rejected before preparation. For profiles that support it, `--force --cluster=off` updates the Android system of an existing stopped machine and keeps the writable disks and an existing cluster. A system-only upgrade requires both the `system_upgrade` profile feature and an Android 11 (API 30) system recipe; enabling the feature alone does not make an Android 9 profile eligible.

Without `--force` `build` refuses an existing machine before any work and suggests starting it or deleting its directory; `--force` needs an existing machine. Preparation checks free space before each storage-heavy stage; tools, OEM inputs, intermediate files and writable disks need far more space than the firmware archive alone.

Every build target prepares its guest the same way: `build` boots the unchanged image of the Android base, remounts its system partitions writable with `adb remount`, which places an overlayfs on the `scratch` partition, installs the files and lets `restorecon` label them inside the guest. The first-stage mount of some bases, such as API 30 x86_64, verifies the vbmeta chain of the system image against the boot parameters. The first remount turns dm-verity off in the top vbmeta and so changes its digest; `build` stops the guest, computes the SHA-256 of the vbmeta chain of the system image and writes the boot parameters of the machine, the `VerifiedBootParams.textproto` of the base with that digest, before the guest boots again. The image and ramdisk of the base stay unchanged. The machine carries these parameters, and `check` and `start` compare their digest with the vbmeta chain of the system image of the machine. dm-verity stays off, so the guest reports the verified boot state `orange`, while the vehicle boots with `green`. A system-only update keeps the boot parameters and requires the new image to match their vbmeta digest.

An x86_64 guest runs the ARM code of the firmware through the Native Bridge of its Android base. The base names a descriptor in `profiles/common/native-bridges/`, which pins an SDK image that carries the translator, each file it donates and the properties that turn the translator on. `build` downloads that image once, extracts the donated files into `.local/profiles/common/native-bridge/`, installs them after the first remount and sets the properties in the property files of the base. A file whose source is ARM code stays that of the base when the base file is code of the guest processor, such as a vendor shell that runs before the Native Bridge starts. A system APK that extracts its native libraries gets those of the ABIs of the guest.

A build target with a different SDK base retains the profile's opt-in to verify SELinux file labels. The policy inputs and outputs still have to match their pins for the selected base.

Profiles using `qg-runtime` keep emulated NVRAM in `/data/user_de/0/com.voyemu/nvram` inside the guest. The first caller atomically creates it from the read-only `/system/etc/nvram` seed; later calls from OEM processes share the same file, which survives a cold boot in the machine's writable Android disk. Clearing the Android app data of `com.voyemu` removes this state, so the next access creates it from the seed again.

## Offline preparation

`--offline` on `deps`, `fetch` and `build` uses only files already in the `.local` roots and fails when a pinned input is missing. Successful preparation does not prove that every OEM application works; that is checked by acceptance on a running machine.

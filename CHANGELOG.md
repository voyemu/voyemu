# Changelog

English | [Русский](CHANGELOG.ru.md) | [README](README.md)

## 1.0.0-beta7

### Fixes

- Windows: `fetch` of a Free profile whose update archive holds zstd patches, such as Free 6.0.3, 6.11.1, 7.3.1 and the Russian RC firmware, no longer stops because no codec library is installed. Voyemu decodes these patches with the zstd decoder compiled into it on every host, so `fetch` no longer loads a library from the Android Emulator on macOS and Linux either.
- Preparing a machine no longer fails the wallpaper step when the Android guest prints its own lines before the step's completion marker, such as the `SELinux: Loaded file_contexts` notice that `restorecon` emits on Free 6.0.3. The step now reads the marker as the last line of the guest output; a guest that does not reach the marker, or reports a failure, still repeats or fails as before.

### API

- In a parallel `session.ui` read, a screen whose tree the Android UI observer rejects names the reason in `error_code`, and with explicitly selected screens also in `error`, as a rejected read of one screen does. The complete tree of the other screen is kept and the result stays `partial`.
- The Android UI observer no longer rejects a read with `TREE_REJECTED` when a display that the read does not cover changes, such as the rear screen during a read of the primary screen, or when a read display reports a change that keeps its size, rotation, density and name. When the geometry of a read display changes during the read, `session.ui` reads again within its deadline.
- An Android `session.ui` tree holds only the windows that the screen shows and the views that they draw. The guest observer leaves out windows that the WindowManager does not show, has not drawn or that have no area on the display, such as a status bar of zero height, and views that are not `VISIBLE`, are transparent or have no size, each with its subtree. A node outside the screen, such as a list row scrolled past the display edge, has `visible: false` instead of `true`. Windows no longer carry `visible`, `has_surface`, `drawn` and `view_visible`, nodes no longer carry `view_visibility` and `shown`, and the `window_hidden` occlusion is gone; `clipped_bounds` is the part of a node inside its window, the display and its ancestors. See `docs/how/api.md`.

### Command line

- `voyemu machine snapshot MACHINE_PATH --name NAME` saves the writable Android and QNX disks of a stopped machine in `.local/snapshots/`, and `voyemu machine restore MACHINE_PATH --name NAME` puts them back when the machine preparation matches; each restored guest makes a cold boot the next time it is enabled. Without a restore, Quick Boot is unchanged. See `docs/how/launch.md`.

### Hosts

- Voyemu pins Android Emulator 37.3.10 instead of 36.3.10 on every host; `deps` installs it. A Windows machine prepared with 36.3.10 stops with `ANDROID_RENDERER_POLICY` and must be prepared again with `build`.
- The `gpuMode` of a profile takes the renderers of Android Emulator 37: `auto`, `host`, `software`, `lavapipe`, `swiftshader` and `swangle`. Emulator 37 no longer has `auto-no-window`, `swiftshader_indirect` and `guest`, so `build` and `start` reject them; the published profiles use `host`. See `docs/how/profiles-machines.md`.

### Preparation

- A source checkout takes locally built assets from `.local/build/assets/SHA256SUMS`, which `cmake -DKIND=<kind> -P src/dev/ci/assets-local.cmake` builds and writes, instead of `VOYEMU_LOCAL_ASSETS`. `check` rejects a machine prepared on such assets with `ASSET_UNPUBLISHED` until it is prepared again on published assets; see `docs/dev/ci.md`.
- `build --force --cluster=off` of an existing machine refuses a profile without an Android 11 (API 30) system recipe before it inspects or changes the machine, even when the profile enables `system_upgrade`.

### Profiles

- Free RC1: `fetch` imports the inner firmware archive `update.zip` instead of the partition snapshot, so a new RC1 machine needs this archive. The profile pins the QNX images of the archive; the cluster is not prepared yet.
- Added the experimental `free-11-russian-20251113-rc13.1` and `free-11-russian-20250510-rc7.1` profiles with Android 11 multimedia from the firmware update archive of the Free Sport+ RC13.1 and RC7.1 firmware.
- QNX cluster: every hardware adapter is named by the ID of its profile. Machines with a cluster prepared with beta6 or earlier stop with `MACHINE_OUTDATED` and must be prepared again with `build`.

- New Free 6.11.1, 7.3.1, RC1, RC7.1 and RC13.1 machines carry the OEM `busybox` at `/vendor/bin/busybox` with the mode, owner and SELinux label it has in the car.
- New Free 6.0.3 and NXP RC45 machines carry the OEM `busybox` at `/system/bin/busybox` with the mode, owner and SELinux label it has in the car. New Free 6.0.3 machines also carry the copy at `/sbin/busybox` with its own mode, owner and label; NXP RC45 machines do not carry it yet.
- New Free 6.0.3 machines run the `qvm_telnetd` service of the car, which starts a root telnet shell of `/sbin/busybox` on port 23 inside the guest. The service and its script come from the car vendor partition, so `fetch` of a Free 6.0.3 machine needs the firmware archive again; `android.vehicle_services` of `profile.json` declares such services.
- New Free 6.11.1, 7.3.1, RC1, RC7.1 and RC13.1 and Passion 2.1.4.80 machines install the SELinux files of the car system, system_ext, product and vendor partitions unchanged; the emulator and Voyemu policy is added in a separate ODM layer. Before, preparation patched the car policy files.
- New Free 6.11.1, 7.3.1, RC1, RC7.1 and RC13.1 machines label `/private/configs/token` and its parents with the label of the car file contexts. Before, preparation gave them a type that the car policy does not define.
- New Free 6.0.3 and NXP RC45 machines install the SELinux files of the car system and vendor partitions unchanged; the emulator and Voyemu policy is added in a separate ODM layer. Before, preparation patched the car policy files.
- New Free 6.11.1, 7.3.1 and RC1 machines disable the Launcher3 and Quick Search Box apps of the Android base, as Free 6.0.3 machines already do; the car has neither app.
- New Free 7.3.1, RC1, RC13.1 and RC7.1 machines install the OEM Setting app with its own `versionCode`. Before, preparation raised it from 1 to 2.
- New Passion machines keep the notification channels of the OEM Music, Video and Camera services, including their sound. Before, preparation moved them to silent channels of its own.
- New machines report the product identity of the car build: Free NXP RC45 keeps the `en-US` product locale of its system and the OEM device name instead of `Voyemu NXP`; Free 6.11.1 sets `ro.build.product` and `ro.build.product_3rdparty`; Free RC7.1, RC13.1 and RC1 report the `ro.build.product_3rdparty` value of their firmware (`f6805h`, `f6811`, `f6811`) instead of `f6802h`.
- The Passion cluster no longer runs the debug observation of its bring-up: the `pidin` sampler, the `slog2info -w` log watch and the serial markers with process, display and log dumps. The QNX startup script keeps the display carrier, the compositor restarts and the readiness line the host reads.
- New Free 6.11.1, 7.3.1, RC1, RC7.1, RC13.1, NXP RC45 and Passion machines keep the playback volume of the firmware at a cold boot, at a checkpoint restore and when a checkpoint is saved. Before, preparation and the steering-wheel provider set every stream to zero or to its minimum.
- New Free 7.3.1, RC1, RC7.1 and RC13.1 machines no longer set the `ignoreActivation` property from their bootstrap service. As in the car and in Free 6.11.1, the OEM UserCenter sets it after it reads the activation state from the NVRAM.
- The synthetic phone of Free and NXP RC45 machines has no built-in Russian contacts and accepts numbers of 3 to 20 digits with an optional leading `+` instead of only `+7` and ten digits; contacts come from `multimedia.phone.configure`. It dials the number the OEM phone passes instead of matching it to a configured `+7` contact. The README no longer lists the synthetic phone scenario among the features of Free 7.3.1 and Passion.
- New Free 6.11.1, 7.3.1, RC1, RC7.1 and RC13.1 machines set the product locale of the car build: `zh-CN` for 6.11.1 and 7.3.1, `ru-RU` for RC7.1 and `ar-SA` for RC1 and RC13.1. Before, they kept the `en-US` locale of the Android base.

### Network

- After `setenforce 0` from a root shell of the multimedia, Voyemu still gains root in Android and configures the network between the guests, as the car keeps working in a permissive SELinux mode. Before, both steps required the enforcing mode and left the network unconfigured.

### Known limitations

- Android UI observations can be incomplete.
- Voyemu does not emulate the cloud of the vehicle maker and provides no account; what the OEM applications show without the cloud is listed in `docs/how/cloud.md`.
- Free 6.0.3 and Free NXP RC45 have no `x86` build target.
- Free RC13.1 and Free RC7.1 are added but not yet verified on a running machine.
- Every Android profile runs the OEM applications of the firmware on the Android system of the Google SDK image, not on the system partition of the car. Free 6.0.3 stays on the SDK system because the media, camera and audio services of the car system are 32-bit ARM code, which Apple Silicon cannot run.
- Free 6.0.3: the Android system runs no 32-bit ARM code of the firmware. Pinyin and handwriting input of the OEM keyboard and the online sources of the OEM media application do not work, and the OEM media provider, update, tuner, TSP, QingPlay, CarPlay, child space and HiSight applications are not installed.
- Free 6.0.3 machines set the playback volume to zero on a cold boot and after a checkpoint restore.
- The phone of the Free and NXP RC45 profiles talks to a synthetic Bluetooth peer through the Bluetooth adapter of Voyemu instead of the OEM adapter of the firmware. Voyemu has no virtual Bluetooth controller, so a real phone cannot connect. The phone book stays empty until `multimedia.phone.configure` sets contacts.
- Passion: `multimedia.phone` accepts only numbers of `+7` followed by ten digits.
- The secondary and rear Android screens are virtual displays that an Android application of Voyemu creates, so their display IDs can change between boots, and preparation patches OEM applications to place their windows on these displays.
- The Free profiles replace OEM vehicle services, such as the CAN bus, vehicle signal, power, key, audio policy and settings services, with Voyemu implementations over its vehicle model.
- To read the Android UI, Voyemu adds its view bridge to the Android framework of the machine.
- An Android `session.ui` tree still includes windows that an opaque window above them covers.
- Passion: the car build has no root ADB, but Voyemu switches ADB of the machine to root to prepare and control it.
- Linux without an X11 or Wayland display: an Android guest with `gpuMode` `host`, which the published profiles use, does not start; `swangle` renders without a display.

### Known issues

- On Free 7.3.1, `session.ui` can return `TREE_REJECTED` instead of the current UI tree.
- Free RC7.1: `fetch` from the firmware update archive stops with `QNX_IMPORT_PINS` because Voyemu has no cluster adapter for the QNX images that the profile pins, and it keeps none of the Android files extracted before.
- `fetch` of a large firmware archive, such as Free 6.0.3, 6.11.1, 7.3.1 or Passion, reads the Android system image many times while it extracts files and shows no progress in this step, which can take more than an hour.
- Free 6.0.3: the OEM analytics service `com.qinggan.analytics.service` can stop with `UnsatisfiedLinkError`, and its crash dialog takes the focus of the screen.

## 1.0.0-beta6

**The QNX instrument cluster of the Passion profile is experimental and is prepared only into machines that are built anew. Passion machines prepared with beta5 keep starting as in beta5; they do not need a rebuild.**

The profile now imports `tz.mbn` from the OTA package inside the firmware archive, so `fetch` needs the archive again. `build` refuses an existing machine, so the new machine gets its own directory:

```sh
voyemu fetch passion-11-russian-20260403-2.1.4.80 --source=/path/to/OIB_8155_H53Y3632802AW.zip
voyemu build passion-11-russian-20260403-2.1.4.80 machines/passion-beta6
```

The installed applications, files and settings of the earlier Passion machine stay in that machine and are not carried over; see `docs/how/profiles-machines.md`.

Beta6 adds the QNX instrument cluster of the Passion profile, build targets for x86 hosts and the host microphone on request.

### Hosts

- Free 6.11.1, Free 7.3.1 and Free RC1 declare the `x86` build target next to `arm`; the `x86` target of Passion, which beta5 already had, now runs with its own development kernel. On a host with an x86_64 processor `deps` and `build` take `x86`, and `--target` selects either target; the pinned Android Emulator boots only an Android guest with the ABI of the host processor, so an arm64 multimedia does not run on an x64 host. The QNX guest stays arm64 and runs in software emulation on an x64 host; see `docs/how/guests.md` and the build targets of `docs/how/preparation.md`.
- When preparing new Free 6.11.1 and 7.3.1 machines, Voyemu patches the QNX hypervisor image so that its startup uses zero instead of reading a boot timer that is unavailable under software emulation.
- Linux and macOS: a umask of 0002 no longer keeps the QNX cluster paused. The launcher now denies group and other users write access to its QEMU control sockets even under such a umask.
- Linux and macOS: after a reboot, the Android readiness check accepts on the secondary display the activity that Android resolves as the secondary HOME, not only the OEM one, so a machine with another secondary home screen becomes ready.

### Profiles

- Passion: the experimental QNX instrument cluster is prepared for machines that are built anew and acknowledges every revision of the vehicle model it receives, which does not mean that it shows every value.
- QNX cluster: in long sessions, the growth of the QNX console log no longer interrupts the communication between Android and QNX.
- Free 6.11.1 and 7.3.1: in machines that are built anew, the QNX cluster plays the OEM startup sequence of the active theme again. The welcome animation starts, and the virtual MCU keeps the confirmed settings in the QNX userdata between cold boots. Machines prepared with beta5 keep starting without a rebuild.
- Free RC1: `capture.json` names the RC1 profile and no longer lists the rescue-partition theme tree or the Baidu navigation package of the Chinese firmware. `fetch --source=adb --serial SERIAL` can capture the cluster images of RC1 from a vehicle; an RC1 machine still starts without the cluster.

### Preparation

- The `x86` build target of Free 6.11.1, Free 7.3.1 and Free RC1 prepares the multimedia from the x86_64 system image with the `qinggan-11` x86_64 development kernel; the `x86` target of Passion uses its own `passion` kernel. In an x86 guest, the ARM code of the firmware runs through Android Native Bridge.
- The display geometry of the Android readiness check comes from the profile (PR #7, Ivan Zuev).
- On Free 6.11.1 and 7.3.1, when ADB disconnects while the wallpaper is applied, preparation repeats the whole step once ADB reconnects to the same Android boot.

### API

- `start --microphone=yes`, `restart --microphone=yes` and `session.start` with `microphone: true` give Android the default audio input of the host for one session; without the request the emulator opens no recording device of the host, and the request is never stored in the machine or its launch specification. `session.status` reports under `deliveries.android.microphone` whether the microphone is on; see `docs/how/launch.md`.
- `session.restart` keeps waiting within its deadline when Android is temporarily unavailable during the verification of the restart; only the deadline, an exited guest or a different SDK target ends it with an unknown outcome.

### Known limitations

- Android UI observations can be incomplete.
- Voyemu does not emulate the cloud of the vehicle maker and provides no account; what the OEM applications show without the cloud is listed in `docs/how/cloud.md`.
- Free 6.0.3 and Free NXP RC45 have no `x86` build target.

### Known issues

- On Free 7.3.1, `session.ui` can return `TREE_REJECTED` instead of the current UI tree.

## 1.0.0-beta5 — 2026-12-01

Beta5 installs every part of Voyemu that is built in CI the same way on macOS, Linux and Windows. The launcher no longer builds anything on the user's machine. On Free 6.0.3, the QNX cluster plays the OEM startup sequence again.

### Installation

- `deps`, `fetch` and `build` install the Java runtime, the e2fsprogs helpers, the QNX guest modules, the QNX cluster engine, the development kernels and Voyemu's own Android components through one installer. Every asset is checked against its pinned SHA-256 and kept in one cache, `.local/toolchains/downloads/assets`.
- Offline, an asset that is already cached is used; without it, the command stops with `DOWNLOAD_OFFLINE`. An asset that is not published yet stops it with `ASSET_MISSING`. The launcher no longer falls back to building such an asset on the host.
- Preparation takes the compiled Java code and the linked resources of Voyemu's own Android components from the CI-built `android-java` asset; it no longer needs a JDK or aapt2 on the host. The `--jdk` option is removed.
- `deps` no longer installs CMake and Ninja from the Android SDK. Existing installations keep working without a reinstall.
- On Windows, the QNX cluster engine is installed only from its release asset, as on macOS and Linux.
- Every third-party download whose license allows redistribution now comes from one byte-for-byte mirror in voyemu-deps with its original SHA-256. Android SDK packages and system images stay on dl.google.com under the Android SDK License Agreement. Every pinned download in CI and in the launcher retries server errors, such as HTTP 618 from GitHub.

### Network

- Without `--network=yes`, the Android guest no longer reaches the internet through the network that the emulator provides on its own; OEM cloud applications show the same offline state on every host.

### Profiles

- Passion: the native `hab-socket` component is now built in CI, so a clean Passion 2.1.4.80 multimedia build works.
- Passion: the HAB channel handles of Voyemu no longer overlap the channel ids of the OEM HAB driver, in both the multimedia `libuhab` and the QNX cluster.
- Free 6.11.1 and 7.3.1: the rear-screen app (ThirdScreen) shows its overlays on the rear display.
- Free 6.0.3: the QNX cluster plays the OEM startup sequence of the active theme on cold boot again. The cluster graphics processes start with the OEM initial arguments after the OEM settings, HMI and theme services are ready, and the virtual MCU keeps confirmed OEM settings in the QNX userdata across cold boots.

### Preparation

- When the configured HOME is not declared, machine preparation reports the shape and size of the HOME activity query answer.
- Free 6.0.3: preparation no longer stops with `FRAMEWORK_BRIDGE_SEMANTICS` while building the framework with the view bridge. The bridge strings push some framework strings past index 65535, and the wider string load that this needs is now accepted as unchanged.

### For developers

- `VOYEMU_LOCAL_ASSETS` lets the launcher use a locally built asset before its release is published; see `docs/dev/ci.md`.

### Known limitations

- The QNX instrument cluster is currently unavailable in the Passion profile.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- On Free 6.11.1 and 7.3.1, the QNX cluster starts its graphics processes without waiting for the OEM settings, HMI and theme services and keeps no settings between boots, so the OEM startup sequence may be skipped.
- On Free 6.11.1 and 7.3.1, a factory build can exit with code `4` if ADB disconnects while applying the Android wallpaper. A reliable fix has yet to be confirmed.
- Free 7.3.1: continuous video playback, photo display and DVR preview are not yet consistently verified in a combined cold session. The Android UI observer can reject the current UI tree with `TREE_REJECTED`, leaving the application state unconfirmed.
- After the Android UI observer overruns its deadline, the guest ViewServer can stay running; later `session.ui` reads, selector taps and selector screenshots fail with `TREE_REJECTED` until the multimedia restarts.

## 1.0.0-beta4 — 2026-11-30

Beta4 makes the launcher behave the same on macOS, Linux and Windows in more places and removes the system libraries it needed on Linux. Android sessions keep the HOME screen that the machine holds.

### Hosts

- HTTPS downloads and the connection to the Android emulator use the same curl with Mbed TLS on every host. Voyemu trusts the root certificates of the system: the Windows certificate store, the macOS keychain or the CA bundle of the Linux distribution. On Linux, Voyemu no longer needs the system libcurl or OpenSSL `libcrypto`.
- Voyemu takes a proxy from the `https_proxy`, `all_proxy` and `no_proxy` environment variables on every host. On Windows, the system proxy settings no longer apply.
- Machine state files, API admission records and provider requests are locked and written the same way on every host.

### Android

- A session starts the HOME activity that the machine holds. Preparation sets the HOME of the firmware; when you select another HOME in Android, later sessions start that one.
- Stopping a session waits for the Android emulator to exit; the first `stop` on Linux no longer ends with `ANDROID_STOP_TIMEOUT_UNKNOWN`.
- A warm Android reboot no longer reports readiness from the previous boot.
- `multimedia.usb.attach` keeps the result of a completed plug when the guest volume check does not fit into the request deadline; on Windows, the first attach of a drive no longer fails with `ANDROID_STARTUP_DEADLINE`.
- `session.ui` reads every Android observation from the attached-window tree and reports more view properties, such as text selection, checked and scrollable state, drawables and colours.

### Profiles

- Free 6.11.1: the Android UI observer works on the ARM and x86_64 targets.
- Passion: Voyemu imports flat OTA payloads and unpacked firmware updates.

### Preparation

- A machine can be prepared directly on another disk and still be checked after it is moved.

### Known limitations

- The QNX instrument cluster is currently unavailable in the Passion profile.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- On Free 6.0.3 (`free-09-chinese-20260106-6.0.3`), the QNX cluster shows the wrong startup animation.
- On Free 6.11.1 and 7.3.1, a factory build can exit with code `4` if ADB disconnects while applying the Android wallpaper. A reliable fix has yet to be confirmed.
- On Free 6.11.1 and 7.3.1, the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- Free 7.3.1: continuous video playback, photo display and DVR preview are not yet consistently verified in a combined cold session. The Android UI observer can reject the current UI tree with `TREE_REJECTED`, leaving the application state unconfirmed.
- A clean Passion 2.1.4.80 multimedia build fails because the release lacks the native `hab-socket` component.

## 1.0.0-beta3 — 2026-11-25

### Command line

- Voyemu automatically registers the Android emulator with ADB at startup. It appears in `adb devices` without a manual `adb connect` and disappears when the machine stops.

### Known limitations

- The QNX instrument cluster is currently unavailable in the Passion profile.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- On Free 6.0.3 (`free-09-chinese-20260106-6.0.3`), the QNX cluster shows the wrong startup animation.
- On Free 6.11.1 and 7.3.1, a factory build can exit with code `4` if ADB disconnects while applying the Android wallpaper. A reliable fix has yet to be confirmed.
- On Free 6.11.1 and 7.3.1, the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- Free 7.3.1: continuous video playback, photo display and DVR preview are not yet consistently verified in a combined cold session. The Android UI observer can reject the current UI tree with `TREE_REJECTED`, leaving the application state unconfirmed.
- A clean Passion 2.1.4.80 multimedia build fails because the release lacks the native `hab-socket` component.

## 1.0.0-beta2 — 2026-11-23

Beta2 adds the experimental Free Sport+ RC1 profile and a virtual USB drive with test music, videos and photos. It improves Android startup, the interface and machine preparation. On Windows, `deps` now installs the QNX cluster engine.

### Profiles

- Added the experimental `free-11-russian-20260318-rc1` profile with Android 11 multimedia.
- The Passion cluster has a catalog of 1,598 OEM SOME/IP signals, including speed, gear and door status. The `vehicle.fields` API reports the signal description and format. Passion scenarios saved with the previous catalog need to be recreated.
- Free 7.3.1: improved cold startup of multimedia and cluster, startup drive mode handling, and Android UI observation. The OEM DVR can use the virtual rear camera, and OEM Video and Gallery can discover the virtual USB drive.

### Multimedia

- USB drive: every profile has a virtual USB drive with test music, videos and photos generated by Voyemu; it is plugged into the multimedia by a control next to the wheel or `multimedia.usb.attach` and `multimedia.usb.detach`, and Android mounts it as a USB stick for the OEM Music, Video and Gallery. Free 6.0.3 and Free NXP RC45 boot the Android 9 development kernel with USB mass storage.

### Interface

- Window: Voyemu draws the toggles, the selected radio option and the light panel background itself instead of using OEM textures; the gear, scale and language radios are as high as the input fields.
- The multimedia power, USB and rear-screen buttons share a row in that order from left to right.

### Command line

- Console of `deps`, `fetch` and `build`: phases, each download with its size, progress, rate and remaining time, each extraction and each step already installed, in the language of the command output; `build` ends with its time and the command that starts the machine. A failed download names its cause. A disk space error names the free and required space, how much to free and the installation root, and `deps` and `fetch` keep 2 GiB free instead of 20 GiB.
- Command log: every command except `check`, `list` and `status` writes its records to `.local/build/logs/<command>-<time>.log`, and the newest 20 logs stay; a failed or interrupted command names its log. `--verbose` on `deps`, `fetch`, `build`, `start` and `restart` also prints the records on `stderr`.
- Ctrl+C stops `deps`, `fetch`, `build` and `start`, removes partial downloads and temporary files and exits with code `130`; an interrupted `start` stops the session it started.
- Paths in CLI options may be relative, start with `~/` and contain symbolic links.
- Errors: a failure without its own code reports `FILESYSTEM` with the operation, the path and the reason given by the system, or `SYSTEM` or `JSON` with its reason, instead of `INTERNAL_ERROR`.

### Machine preparation

- `build` refuses an existing machine. For profiles that support it, `build --force` updates the Android system of an existing stopped machine and keeps its writable disks.
- Preparation and installation locks are OS file locks that the system releases when the process exits, so a killed `build` no longer blocks the next one.
- There is no default profile: `deps` without a profile installs only the tools, and `deps` and `build` reject an unknown profile.

### Windows

- QNX cluster on Windows: `deps` installs the QNX engine of Windows, built in CI from the patched QEMU source, from its pinned release asset, as on macOS and Linux.

### Known limitations

- The QNX instrument cluster is currently unavailable in the Passion profile.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- On Free 6.0.3 (`free-09-chinese-20260106-6.0.3`), the QNX cluster shows the wrong startup animation.
- On Free 6.11.1 and 7.3.1, a factory build can exit with code `4` if ADB disconnects while applying the Android wallpaper. A reliable fix has yet to be confirmed.
- On Free 6.11.1 and 7.3.1, the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- Free 7.3.1: continuous video playback, photo display and DVR preview are not yet consistently verified in a combined cold session. The Android UI observer can reject the current UI tree with `TREE_REJECTED`, leaving the application state unconfirmed.

## 1.0.0-beta1 — 2026-11-18

First public release. Voyemu runs a vehicle's Android multimedia applications and QNX instrument cluster on macOS, Windows and Linux from firmware profiles. On Windows the cluster needs the CI-built QNX engine, which is not published yet; until then machines run without the cluster.

- Profiles
  - Free 6.0.3 (`free-09-chinese-20260106-6.0.3`) with multimedia and cluster.
  - Free 6.11.1 (`free-11-chinese-20250710-6.11.1`) with multimedia and cluster.
  - Free 7.3.1 (`free-11-chinese-20260731-7.3.1`) with multimedia and cluster.
  - Free NXP RC45 (`free-09-chinese-20221230-nxp-rc45`) with multimedia.
  - Passion (`passion-11-russian-20260403-2.1.4.80`) with multimedia and an experimental cluster.

  The Free profiles run on the Free/Dreamer platform. The QNX hardware adapters `sa8155-qinggan09`, `sa8155-qinggan11-611` and `sa8155-qinggan11-731` and their error codes use its internal designations `qinggan09` and `qinggan11`.

- Preparation: pinned tools through `deps`, OEM input import through `fetch` from a local update archive or over ADB, and Android/QNX machine preparation through `build`; Free 7.3.1 and Passion support an Android-only rebuild that preserves user disks.
- Portable machines: a prepared machine embeds its profile and resources; persistent Android/QNX disks keep installed applications, files and settings across cold boots and copies of a stopped machine.
- Lifecycle: `start`, `restart`, `status`, `stop`, `check` and `patch` with positional machine paths, `--cluster=on|off` and `--multimedia=on|off`; command output in English, Russian or Chinese chosen by `--lang` or the host language.
- Unified window with the QNX cluster, two Android multimedia screens with the OEM boot animation of each screen until Android is ready, vehicle parameters and steering-wheel controls; on Free 6.11.1 and 7.3.1 the cluster plays its OEM startup sequence at power-on; 50/75/100% zoom and an English/Russian/Chinese interface.
- Screens window with the other screens of the vehicle, opened by a control next to the wheel: the rear-seat screen of Free 6.11.1 and 7.3.1 with the OEM rear-screen application and its boot animation, and the second QNX screen of Passion, 1280×720, with its OEM startup video; the Voyemu API addresses them as `rear` and `hud`.
- Synthetic phone scenario with Russian contacts, `+7` incoming and outgoing calls and OEM answer/hangup input; no real calls are made.
- Cluster data channel on the Free 6.0.3, 6.11.1 and 7.3.1 profiles: one persistent connection to the cluster with the OEM heartbeat carries the phone call, media and turn-by-turn data from the OEM APIs in OEM IVC frames; the OEM `SystemPolicy` and `QGBus` imported from the firmware produce this data as in the vehicle; `cluster.ipk.history` reads the sent and received frames without their text.
- OEM service `qg.carsignal` on the Free 6.0.3, 6.11.1 and 7.3.1 profiles: one implementation answers as a parked vehicle without the multimedia MCU, so the OEM applications stop waiting for it.
- Drive mode at ACC ON on the Free 6.0.3, Free NXP RC45, Free 6.11.1 and 7.3.1 profiles: the CanBus component handles the BCM PEPS power mode as the OEM component of each firmware, so a guest starts in Eco and a logged-in account in its saved drive mode; `vehicle.mode.history` reads the accepted `DRIVING_MODE_SET` and `IVI_SOC_MODESET` commands in order.
- Voyemu API (`schema: 1`) through `voyemu test`: session ownership, vehicle state, input, UI observations with the live drawable state of Android views and the Kanzi node tree of the Free 6.0.3, 6.11.1 and 7.3.1 clusters with typed node properties, CAN observations, waits, logs, operation receipts and joint screenshots of all three screens; QNX frames over local gRPC.
- Pinned dependencies: every download is fixed by URL and SHA-256; a mismatch stops preparation. The development kernels with the CAN driver of the Free 6.0.3, 6.11.1 and 7.3.1 profiles are built in CI and published as release assets.
- Native C++ host built with Zig; machine preparation needs no JDK: a minimal Java runtime, the Java helper and the guest Java code are built in CI and installed by `deps`; English/Russian documentation and embedded third-party license notices.

### Known limitations

- The Passion cluster has no UI tree.
- Android observations can be partial.
- Command or screenshot success does not prove a visible result.
- Real calls, host microphone input and OEM cloud services are outside the scope of Voyemu.
- The project excludes original firmware materials, which fall outside the project license.

### Known issues

- The QNX instrument cluster shows the wrong startup animation on the `free-09-chinese-20260106-6.0.3` profile.
- On Free 6.11.1 and 7.3.1, preparing a factory machine can exit with code `4` if ADB disconnects while applying the Android wallpaper. A copy of a Free 7.3.1 machine requires a successful base build.
- On Free 6.11.1 and 7.3.1, the rear-seat screen app (ThirdScreen) crashes when SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.

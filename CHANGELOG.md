# Changelog

English | [Русский](CHANGELOG.ru.md) | [README](README.md)

## 1.0.0-beta7 — 2026-12-07

### Upgrading from beta6

1. Run `deps`: it installs the new Android Emulator 37.3.10.
2. `free-09-chinese-20260106-6.0.3` and `free-11-russian-20260318-rc1`: run `fetch` again. `free-11-russian-20260318-rc1` now needs the firmware archive `update.zip` from the update archive, not the partition snapshot.
3. Prepare all machines again with `build`.
4. API clients of `session.ui`: some fields are gone, see "API" below.

### Machine snapshots

A snapshot returns a machine to a saved state: its apps, settings and data. Use it, for example, to start every test from the same state or to undo a failed app installation.

- `voyemu machine snapshot MACHINE_PATH --name NAME` saves the disks of a stopped machine in `.local/snapshots/`.
- `voyemu machine restore MACHINE_PATH --name NAME` puts them back. A snapshot can be restored only if the preparation of the machine has not changed since the snapshot.
- A snapshot does not keep the memory of the guests. The first start after a restore fully boots Android and QNX, without Quick Boot.
- See `docs/how/launch.md`.

### Profiles

- New experimental profiles: `free-11-russian-20251113-rc13.1` and `free-11-russian-20250510-rc7.1`. They run the multimedia only.

### Closer to the car

- SELinux: all profiles use the SELinux policy of the car unchanged. Voyemu adds its own rules separately.
- busybox: all profiles except `passion-11-russian-20260403-2.1.4.80` have the OEM `busybox` of the car, in the same places and with the same permissions. `free-09-chinese-20221230-nxp-rc45` does not have its copy in `/sbin` yet.
- `free-09-chinese-20260106-6.0.3` runs the car service `qvm_telnetd`. It opens a root shell on port 23 inside the guest, as in the car.
- Volume: all profiles except `free-09-chinese-20260106-6.0.3` keep the volume of the firmware. Before, it was set to zero.
- Apps: `free-11-chinese-20250710-6.11.1`, `free-11-chinese-20260731-7.3.1` and `free-11-russian-20260318-rc1` no longer show Launcher3 and Quick Search Box of the Android base. The car has neither app.
- Activation: on `free-11-chinese-20260731-7.3.1`, `free-11-russian-20260318-rc1`, `free-11-russian-20250510-rc7.1` and `free-11-russian-20251113-rc13.1` the OEM UserCenter reads the activation state itself, as in the car.
- `passion-11-russian-20260403-2.1.4.80`: the OEM Music, Video and Camera notifications keep their sound.
- The machine reports the model name and system language of the car.
- Phone in all profiles except `passion-11-russian-20260403-2.1.4.80`: no built-in contacts. Contacts come from `multimedia.phone.configure`. Any number of 3 to 20 digits works, not only `+7` numbers.

### API

- `session.ui` returns only what the screen shows. Hidden windows and views are left out, such as a status bar of zero height. A view outside the screen, such as a list row scrolled past the edge, stays in the tree with `visible: false`.
- Removed fields: `visible`, `has_surface`, `drawn` and `view_visible` of windows, `view_visibility` and `shown` of nodes, and `window_hidden`. `clipped_bounds` is the part of a node that is inside its window and the screen. See `docs/how/api.md`.
- `session.ui` fails with `TREE_REJECTED` less often. A change on another screen no longer breaks the read. If the screen size, rotation or density changes, `session.ui` reads the screen again.
- When `session.ui` reads two screens and one fails, the result names the reason in `error_code` and keeps the tree of the other screen.

### Fixes

- `fetch` no longer needs the zstd library. Before, it stopped on Windows for all profiles except `free-09-chinese-20221230-nxp-rc45` and `passion-11-russian-20260403-2.1.4.80`. The zstd decompressor is now built into Voyemu.
- Preparing `free-09-chinese-20260106-6.0.3` no longer fails at the wallpaper step.
- Network between the guests works after `setenforce 0` in the multimedia, as in the car.
- `deps` and `build` no longer stop with `DEPS_METADATA` when another program that uses the Android SDK has written its `platform-tools/package.xml`. Voyemu now accepts such a file of any SDK tool version if it describes the installed `platform-tools`.

### For developers

- Locally built assets are listed in `.local/build/assets/SHA256SUMS`, which `cmake -DKIND=<kind> -P src/dev/ci/assets-local.cmake` writes. This replaces `VOYEMU_LOCAL_ASSETS`. `check` rejects a machine built on such assets with `ASSET_UNPUBLISHED`. See `docs/dev/ci.md`.

### Known limitations

- Voyemu does not emulate the cloud of the car maker and provides no account. What the OEM apps show without the cloud is listed in `docs/how/cloud.md`.
- Android profiles run the OEM apps on the Android system of the Google SDK image, not on the system of the car.
- `free-09-chinese-20260106-6.0.3`: what is written in 32-bit ARM code does not work: pinyin and handwriting input, online media sources, CarPlay, the tuner, child space, HiSight, QingPlay, TSP, updates and the media provider.
- `free-09-chinese-20260106-6.0.3` sets the volume to zero after a cold boot and after a checkpoint restore.
- `free-09-chinese-20260106-6.0.3`: the navigation map cannot be moved to the cluster. The cluster shows the turn-by-turn guidance and lanes, but the map goes to a separate Android display that the machine does not have yet.
- `free-09-chinese-20260106-6.0.3` and `free-09-chinese-20221230-nxp-rc45` have no `x86` build target.
- `free-11-russian-20251113-rc13.1` and `free-11-russian-20250510-rc7.1` are not yet verified on a running machine.
- Phone in all profiles except `passion-11-russian-20260403-2.1.4.80`: a real phone cannot connect, because Voyemu has no virtual Bluetooth controller yet. The phone talks to a synthetic peer. The phone book is empty until `multimedia.phone.configure` sets contacts.
- Phone on `passion-11-russian-20260403-2.1.4.80`: only `+7` numbers with ten digits work.
- The second and rear Android screens can get different display IDs after a reboot.
- In all profiles except `passion-11-russian-20260403-2.1.4.80`, Voyemu replaces some OEM car services with its own: CAN bus, vehicle signals, power, keys, audio policy and settings.
- To read the Android UI, Voyemu adds its own code to the Android framework of the machine.
- `session.ui` can be incomplete. It still includes windows that another window fully covers.
- `passion-11-russian-20260403-2.1.4.80`: the car has no root ADB, but Voyemu uses root ADB to prepare and control the machine.
- Linux without a graphical session (X11 or Wayland): Android does not start.
- Linux: the QNX cluster of `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` does not boot, and `build` waits for it forever at the cold boot check. Prepare these machines with `--cluster=off`. The cluster is not verified on Windows x64.
- `free-11-chinese-20260731-7.3.1` does not build for the `x86` target: preparation stops with `ORIGINAL_NAVI_EGL`. This profile does not work on x64 hosts yet.

### Known issues

- `free-11-chinese-20260731-7.3.1`: `session.ui` can return `TREE_REJECTED` instead of the UI tree.
- `free-09-chinese-20260106-6.0.3`: the OEM analytics service can crash and show a dialog over the screen.

## 1.0.0-beta6

### Upgrading from beta5

1. `passion-11-russian-20260403-2.1.4.80`: to get the experimental QNX cluster, run `fetch` with the firmware archive again and prepare a new machine in a new directory. The profile now imports `tz.mbn` from the OTA package inside the archive. `build` refuses an existing machine. Machines prepared with beta5 keep starting as in beta5.
2. `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: prepare the machine again to get the OEM startup sequence of the cluster. Machines prepared with beta5 keep starting without a rebuild.
3. The installed apps, files and settings of an old machine stay in it and do not move to the new one. See `docs/how/profiles-machines.md`.

```sh
voyemu fetch passion-11-russian-20260403-2.1.4.80 --source=/path/to/OIB_8155_H53Y3632802AW.zip
voyemu build passion-11-russian-20260403-2.1.4.80 machines/passion-beta6
```

### Build targets for x86 hosts

Machines now run on a host with an x86_64 processor.

- `free-11-chinese-20250710-6.11.1`, `free-11-chinese-20260731-7.3.1` and `free-11-russian-20260318-rc1` have the `x86` build target next to `arm`. The `x86` target of `passion-11-russian-20260403-2.1.4.80`, present since beta5, now runs with its own development kernel.
- On an x86_64 host, `deps` and `build` take `x86`. `--target` selects either target.
- The pinned Android Emulator boots only an Android guest with the ABI of the host processor. An arm64 multimedia does not run on an x64 host.
- In an x86 guest, the ARM code of the firmware runs through Android Native Bridge.
- The QNX guest stays arm64. On an x64 host it runs in software emulation. The cluster of `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` does not fully boot this way.
- See `docs/how/guests.md` and the build targets in `docs/how/preparation.md`.

### Host microphone

Android can record from the default audio input of the host for one session.

- `start --microphone=yes`, `restart --microphone=yes` and `session.start` with `microphone: true` turn it on.
- Without the request, the emulator opens no recording device of the host. The request is not stored in the machine or its launch specification.
- `session.status` reports in `deliveries.android.microphone` whether the microphone is on.
- See `docs/how/launch.md`.

### Profiles

- `passion-11-russian-20260403-2.1.4.80`: an experimental QNX cluster in newly prepared machines. It acknowledges every update of the vehicle model it receives, but it does not show every value.
- `free-11-russian-20260318-rc1`: `fetch --source=adb --serial SERIAL` can capture the cluster images from a car. The machine still starts without the cluster. `fetch` no longer looks for the theme tree of the rescue partition and the Baidu navigation of the Chinese firmware.

### Closer to the car

- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the QNX cluster plays the OEM startup sequence of the active theme again. The welcome animation starts. The virtual MCU keeps the confirmed settings in the QNX userdata between cold boots.

### API

- `session.restart` keeps waiting within its deadline when Android is briefly unavailable during the restart check. Only the deadline, an exited guest or a different SDK target end it with an unknown outcome.

### Fixes

- Linux and macOS: a umask of 0002 no longer keeps the QNX cluster paused.
- Linux and macOS: after a reboot, a machine with another home screen on the secondary display becomes ready. Before, the readiness check accepted only the OEM one.
- In long sessions, the growth of the QNX console log no longer breaks the link between Android and QNX.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: when ADB disconnects while the wallpaper is set, preparation repeats the step after ADB reconnects.

### For developers

- The display geometry of the Android readiness check comes from the profile (PR #7, Ivan Zuev).

### Known limitations

- Android UI observations can be incomplete.
- Voyemu does not emulate the cloud of the car maker and provides no account. What the OEM apps show without the cloud is listed in `docs/how/cloud.md`.
- `free-09-chinese-20260106-6.0.3` and `free-09-chinese-20221230-nxp-rc45` have no `x86` build target.

### Known issues

- `free-11-chinese-20260731-7.3.1`: `session.ui` can return `TREE_REJECTED` instead of the UI tree.

## 1.0.0-beta5 — 2026-12-01

### Upgrading from beta4

1. Remove the `--jdk` option from your commands. Preparation no longer needs a JDK or aapt2 on the host.

### Parts built in CI

The launcher no longer builds anything on the user's machine. `deps`, `fetch` and `build` install every part built in CI the same way on macOS, Linux and Windows.

- Every asset is checked against its pinned SHA-256 and kept in one cache, `.local/toolchains/downloads/assets`.
- Offline, a cached asset is used. Without it, the command stops with `DOWNLOAD_OFFLINE`.
- An asset that is not published yet stops the command with `ASSET_MISSING`.
- On Windows, the QNX cluster engine is installed only from its release asset, as on macOS and Linux.
- `deps` no longer installs CMake and Ninja from the Android SDK. Existing installations keep working without a reinstall.
- Third-party downloads that may be redistributed come from one byte-for-byte mirror in voyemu-deps, with their original SHA-256. Android SDK packages and system images stay on dl.google.com under the Android SDK License Agreement.
- Pinned downloads retry server errors.

### Closer to the car

- `free-09-chinese-20260106-6.0.3`: the QNX cluster plays the OEM startup sequence of the active theme on cold boot again. The virtual MCU keeps the confirmed OEM settings in the QNX userdata between cold boots.
- Without `--network=yes`, Android no longer reaches the internet through the network of the emulator. The OEM cloud apps show their offline state.

### Fixes

- `passion-11-russian-20260403-2.1.4.80`: a clean multimedia build works.
- `passion-11-russian-20260403-2.1.4.80`: the HAB channels of Voyemu no longer clash with the channels of the OEM HAB driver, in the multimedia and in the QNX cluster.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the rear-screen app (ThirdScreen) shows its overlays on the rear display.
- `free-09-chinese-20260106-6.0.3`: preparation no longer stops with `FRAMEWORK_BRIDGE_SEMANTICS`.

### For developers

- `VOYEMU_LOCAL_ASSETS` lets the launcher use a locally built asset before its release is published. See `docs/dev/ci.md`.

### Known limitations

- The QNX instrument cluster is currently unavailable in `passion-11-russian-20260403-2.1.4.80`.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the QNX cluster does not wait for the OEM settings, HMI and theme services and keeps no settings between boots. The OEM startup sequence may be skipped.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: a factory build can exit with code `4` if ADB disconnects while the Android wallpaper is set. A reliable fix is not yet confirmed.
- `free-11-chinese-20260731-7.3.1`: continuous video playback, photo display and DVR preview are not yet consistently verified in one cold session. The Android UI observer can reject the UI tree with `TREE_REJECTED`, so the app state stays unconfirmed.
- After the Android UI observer misses its deadline, the guest ViewServer can keep running. Then `session.ui`, selector taps and selector screenshots fail with `TREE_REJECTED` until the multimedia restarts.

## 1.0.0-beta4 — 2026-11-30

### Upgrading from beta3

1. Windows: set a proxy in the `https_proxy`, `all_proxy` and `no_proxy` environment variables. The system proxy settings no longer apply.

### Network connections

The launcher connects to the network the same way on macOS, Linux and Windows.

- HTTPS downloads and the connection to the Android emulator use curl with Mbed TLS.
- Voyemu trusts the root certificates of the system: the Windows certificate store, the macOS keychain or the CA bundle of the Linux distribution.
- Linux: Voyemu no longer needs the system libcurl or OpenSSL `libcrypto`.
- Voyemu takes a proxy from the `https_proxy`, `all_proxy` and `no_proxy` environment variables.

### Home screen

A session starts the home screen (HOME) that the machine holds. Preparation sets the HOME of the firmware. When you select another HOME in Android, later sessions start that one.

### Profiles

- `passion-11-russian-20260403-2.1.4.80`: Voyemu imports flat OTA payloads and unpacked firmware updates.

### API

- `session.ui` reports more view properties, such as text selection, checked and scrollable state, drawables and colours.
- `free-11-chinese-20250710-6.11.1`: the Android UI observer works on the ARM and x86_64 targets.

### Fixes

- Stopping a session waits for the Android emulator to exit. The first `stop` on Linux no longer ends with `ANDROID_STOP_TIMEOUT_UNKNOWN`.
- A warm Android reboot no longer reports readiness from the previous boot.
- `multimedia.usb.attach` keeps the result of a completed plug when the guest volume check misses the request deadline. On Windows, the first attach of a drive no longer fails with `ANDROID_STARTUP_DEADLINE`.
- A machine can be prepared directly on another disk and still be checked after it is moved.

### Known limitations

- The QNX instrument cluster is currently unavailable in `passion-11-russian-20260403-2.1.4.80`.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- `free-09-chinese-20260106-6.0.3`: the QNX cluster shows the wrong startup animation.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: a factory build can exit with code `4` if ADB disconnects while the Android wallpaper is set. A reliable fix is not yet confirmed.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- `free-11-chinese-20260731-7.3.1`: continuous video playback, photo display and DVR preview are not yet consistently verified in one cold session. The Android UI observer can reject the UI tree with `TREE_REJECTED`, so the app state stays unconfirmed.
- `passion-11-russian-20260403-2.1.4.80`: a clean multimedia build fails, because the release lacks the native `hab-socket` component.

## 1.0.0-beta3 — 2026-11-25

### Android emulator in ADB

A running machine appears in `adb devices` by itself.

- Voyemu registers the Android emulator with ADB at startup. A manual `adb connect` is not needed.
- The emulator disappears from `adb devices` when the machine stops.

### Known limitations

- The QNX instrument cluster is currently unavailable in `passion-11-russian-20260403-2.1.4.80`.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- `free-09-chinese-20260106-6.0.3`: the QNX cluster shows the wrong startup animation.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: a factory build can exit with code `4` if ADB disconnects while the Android wallpaper is set. A reliable fix is not yet confirmed.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- `free-11-chinese-20260731-7.3.1`: continuous video playback, photo display and DVR preview are not yet consistently verified in one cold session. The Android UI observer can reject the UI tree with `TREE_REJECTED`, so the app state stays unconfirmed.
- `passion-11-russian-20260403-2.1.4.80`: a clean multimedia build fails, because the release lacks the native `hab-socket` component.

## 1.0.0-beta2 — 2026-11-23

### Upgrading from beta1

1. Windows: run `deps`. It installs the QNX cluster engine, built in CI from the patched QEMU source.
2. Name the profile in `deps` and `build`. There is no default profile. `deps` without a profile installs only the tools, and `deps` and `build` reject an unknown profile.
3. Prepare a new machine in a new directory: `build` refuses an existing machine. In profiles that support it, `build --force` updates the Android system of a stopped machine and keeps its writable disks.
4. `passion-11-russian-20260403-2.1.4.80`: create saved scenarios again. They used the previous signal catalog.

### Virtual USB drive

All profiles have a virtual USB drive with test music, videos and photos for the OEM Music, Video and Gallery.

- Voyemu generates the files.
- A control next to the wheel, `multimedia.usb.attach` and `multimedia.usb.detach` plug and unplug the drive.
- Android mounts it as a USB stick.

### Command output and logs

`deps`, `fetch` and `build` show what they do.

- The console shows the phases, each download with its size, progress, rate and remaining time, each extraction and each step already installed, in the language of the command output.
- `build` ends with its time and the command that starts the machine.
- A failed download names its cause. A disk space error names the free and required space, how much to free and the installation root. `deps` and `fetch` keep 2 GiB free instead of 20 GiB.
- Every command except `check`, `list` and `status` writes a log to `.local/build/logs/<command>-<time>.log`. The newest 20 logs stay. A failed or interrupted command names its log.
- `--verbose` on `deps`, `fetch`, `build`, `start` and `restart` also prints the log records on `stderr`.
- Ctrl+C stops `deps`, `fetch`, `build` and `start`, removes partial downloads and temporary files and exits with code `130`. An interrupted `start` stops the session it started.

### Window

- Voyemu draws the toggles, the selected radio option and the light panel background itself instead of OEM textures.
- The gear, scale and language radios are as high as the input fields.
- The multimedia power, USB and rear-screen buttons share one row, in that order from left to right.

### Profiles

- New experimental profile `free-11-russian-20260318-rc1` with Android 11 multimedia.
- `passion-11-russian-20260403-2.1.4.80`: the cluster has a catalog of 1,598 OEM SOME/IP signals, including speed, gear and door status. `vehicle.fields` reports the description and format of each signal.
- `free-11-chinese-20260731-7.3.1`: better cold startup of the multimedia and the cluster, drive mode at startup and Android UI observation. The OEM DVR can use the virtual rear camera. The OEM Video and Gallery find the virtual USB drive.

### Fixes

- A killed `build` no longer blocks the next one.
- Paths in CLI options may be relative, start with `~/` and contain symbolic links.
- A failure without its own code reports `FILESYSTEM` with the operation, the path and the reason given by the system, or `SYSTEM` or `JSON` with its reason. Before, it reported `INTERNAL_ERROR`.

### Known limitations

- The QNX instrument cluster is currently unavailable in `passion-11-russian-20260403-2.1.4.80`.
- Android UI observations can be incomplete.
- Voyemu does not support real calls, host microphone input or OEM cloud services.

### Known issues

- `free-09-chinese-20260106-6.0.3`: the QNX cluster shows the wrong startup animation.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: a factory build can exit with code `4` if ADB disconnects while the Android wallpaper is set. A reliable fix is not yet confirmed.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the rear-screen app (ThirdScreen) may crash if SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.
- `free-11-chinese-20260731-7.3.1`: continuous video playback, photo display and DVR preview are not yet consistently verified in one cold session. The Android UI observer can reject the UI tree with `TREE_REJECTED`, so the app state stays unconfirmed.

## 1.0.0-beta1 — 2026-11-18

First public release. Voyemu runs the Android multimedia apps and the QNX instrument cluster of a car on macOS, Windows and Linux, from firmware profiles.

### Profiles

- `free-09-chinese-20260106-6.0.3` with multimedia and cluster.
- `free-11-chinese-20250710-6.11.1` with multimedia and cluster.
- `free-11-chinese-20260731-7.3.1` with multimedia and cluster.
- `free-09-chinese-20221230-nxp-rc45` with multimedia.
- `passion-11-russian-20260403-2.1.4.80` with multimedia and an experimental cluster.

### Machines

- `deps` installs the pinned tools. `fetch` imports the OEM files from a local update archive or over ADB. `build` prepares the Android and QNX machine.
- `free-11-chinese-20260731-7.3.1` and `passion-11-russian-20260403-2.1.4.80` can rebuild only Android and keep the user disks.
- A prepared machine holds its profile and resources. Its Android and QNX disks keep the installed apps, files and settings across cold boots and copies of a stopped machine.
- `start`, `restart`, `status`, `stop`, `check` and `patch` take the machine path as an argument, with `--cluster=on|off` and `--multimedia=on|off`.
- Commands print in English, Russian or Chinese, chosen by `--lang` or the host language.

### Window

- One window shows the QNX cluster, two Android multimedia screens, vehicle parameters and steering-wheel controls.
- Each multimedia screen shows its OEM boot animation until Android is ready. On `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` the cluster plays its OEM startup sequence at power-on.
- Zoom 50, 75 or 100%. The interface is in English, Russian or Chinese.
- A control next to the wheel opens the screens window with the other screens of the car: the rear-seat screen of `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` with the OEM rear-screen app and its boot animation, and the second QNX screen of `passion-11-russian-20260403-2.1.4.80`, 1280×720, with its OEM startup video. The Voyemu API names them `rear` and `hud`.

### Phone

- A synthetic phone scenario with Russian contacts, `+7` incoming and outgoing calls and the OEM answer and hang-up controls. No real calls are made.

### Closer to the car

- `free-09-chinese-20260106-6.0.3`, `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: one persistent connection to the cluster with the OEM heartbeat carries the phone call, media and turn-by-turn data in OEM IVC frames. The OEM `SystemPolicy` and `QGBus` from the firmware produce this data, as in the car.
- `free-09-chinese-20260106-6.0.3`, `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the OEM service `qg.carsignal` answers as a parked car without the multimedia MCU. The OEM apps stop waiting for it.
- All profiles except `passion-11-russian-20260403-2.1.4.80`: at ACC ON, the CanBus component handles the BCM PEPS power mode as the OEM component of each firmware. A guest starts in Eco, and a logged-in account in its saved drive mode.

### API

- Voyemu API (`schema: 1`) through `voyemu test`: session ownership, vehicle state, input, CAN observations, waits, logs, operation receipts and joint screenshots of all three screens.
- UI observations include the live drawable state of Android views and the Kanzi node tree of the `free-09-chinese-20260106-6.0.3`, `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` clusters with typed node properties.
- `cluster.ipk.history` reads the sent and received cluster frames without their text.
- `vehicle.mode.history` reads the accepted `DRIVING_MODE_SET` and `IVI_SOC_MODESET` commands in order.
- QNX frames over local gRPC.

### For developers

- Every download is pinned by URL and SHA-256. A mismatch stops preparation.
- The development kernels with the CAN driver of `free-09-chinese-20260106-6.0.3`, `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1` are built in CI and published as release assets.
- The native C++ host is built with Zig. Preparation needs no JDK: a minimal Java runtime, the Java helper and the guest Java code are built in CI and installed by `deps`.
- English and Russian documentation and embedded third-party license notices.

### Known limitations

- Windows: the cluster needs the CI-built QNX engine, which is not published yet. Until then, machines run without the cluster.
- The `passion-11-russian-20260403-2.1.4.80` cluster has no UI tree.
- Android observations can be partial.
- Command or screenshot success does not prove a visible result.
- Real calls, host microphone input and OEM cloud services are outside the scope of Voyemu.
- The project excludes original firmware materials, which fall outside the project license.

### Known issues

- `free-09-chinese-20260106-6.0.3`: the QNX cluster shows the wrong startup animation.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: preparing a factory machine can exit with code `4` if ADB disconnects while the Android wallpaper is set. A copy of a `free-11-chinese-20260731-7.3.1` machine requires a successful base build.
- `free-11-chinese-20250710-6.11.1` and `free-11-chinese-20260731-7.3.1`: the rear-seat screen app (ThirdScreen) crashes when SELinux denies a write to the Android property `qinggan.thirdscreen.standby`.

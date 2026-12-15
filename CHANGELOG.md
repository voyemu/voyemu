# Changelog

English | [Русский](CHANGELOG.ru.md) | [README](README.md)

## 1.0.0-beta7 — 2026-12-15

### Upgrading from beta6

1. Run `deps` to install Android Emulator 37.3.10. It replaces an SDK installed with earlier pins.
2. Run `fetch` again with the original firmware archive for each beta7 profile used with beta6: the list of OEM inputs has changed. If `fetch` rejects an earlier import, move it aside and retry.
3. Prepare new machines with `build`. The beta6 cluster layout is no longer accepted (`MACHINE_OUTDATED`). Apps, settings and files stay in the old machine; preparation in a new directory does not transfer them.
4. Update clients of `session.ui` for the field changes in “API” below.

### Machine snapshots

- `voyemu machine snapshot MACHINE_PATH --name NAME` saves the writable disks of a stopped machine prepared with both Android and QNX in `.local/snapshots/`.
- `voyemu machine restore MACHINE_PATH --name NAME` restores apps, settings and data from those disks. The machine preparation must still match the snapshot.
- A snapshot includes neither guest RAM nor the vehicle scenario. The next start of each guest after a restore is a cold boot. See [launch and sessions](docs/how/launch.md#machine-disk-snapshots).

### Profiles

- Android system generations now also cover Android 9 (API 28) on Free 6.0.3 and Free NXP RC45. `build PROFILE MACHINE --force --cluster=off` can replace the Android system of a compatible stopped machine while keeping its writable disks and any existing cluster. The previous Android system stays on disk. See [Android system generations](docs/how/profiles-machines.md#android-system-generations).
- Free NXP RC45: `fetch` from a vehicle also records how the multimedia connects to the cluster. This read-only survey leaves the profile unchanged and does not add a cluster to the machine.

### Closer to the car

- Voyemu uses the car’s SELinux policy as the basis for each profile and adds the rules needed by the emulator.
- Free profiles use the OEM `busybox`. Free 6.0.3 also runs the OEM `qvm_telnetd` service, which provides a root shell inside the guest.
- Passion 2.1.4.80: the OEM keyboard opens on the screen with the active text field, including the passenger display.
- Passion: the OEM Music, Video and Camera notifications keep their sound.
- Free profiles report the product identity from the firmware. Free NXP RC45, Free 6.11.1 and 7.3.1 also use the firmware’s system language. Passion reports the car’s model and firmware display ID.
- The synthetic phone on Free profiles has no built-in contacts; `multimedia.phone.configure` sets them. Numbers can have 3 to 20 digits with an optional leading `+`.

### API

- `session.ui` omits hidden or undrawn windows and views. A drawn view clipped out of sight, such as a list row scrolled past the edge, stays in the tree with `visible: false`.
- Windows no longer have `visible`, `has_surface`, `drawn` or `view_visible`; nodes no longer have `view_visibility` or `shown`. The `window_hidden` occlusion value is gone. A node’s `clipped_bounds` accounts for its window, the screen and clipping by parent views. See [Voyemu API](docs/how/api.md#visible-windows-and-nodes).
- Changes on another screen no longer interrupt a read. If the screen being read changes size, rotation or density, `session.ui` retries the read. When one of two screen reads fails, the result gives its `error_code` and keeps the other tree.

### Fixes

- Free 6.11.1: preparation now applies the sound balance patch for short arrays in the settings app.
- An Android upgrade switches the CAN observer receipt together with the system. A package-only update keeps the active receipt. On API 28, launch no longer overrides the selected system with the original image.
- Preparation checks the declared CAN observer and verifies the origin of the OEM navigation app for the selected build target.
- On Windows, `fetch` can now unpack firmware archives with zstd compression without a separate library.
- Preparing Free 6.0.3 no longer fails at the wallpaper step. Its OEM analytics service no longer crashes when reading the installed system version.
- Switching Android SELinux to Permissive with `setenforce 0` no longer breaks the interguest link.
- `deps` and `build` accept `platform-tools/package.xml` from other Android SDK tool versions if it describes the installed Platform Tools.
- On macOS and Linux, cluster preparation refreshes an outdated binding to the installed QNX engine instead of rejecting it.

### For developers

- Android Emulator 37.3.10 accepts `auto`, `host`, `software`, `lavapipe`, `swiftshader` and `swangle` in `gpuMode`. The old `auto-no-window`, `guest` and `swiftshader_indirect` values are no longer accepted by Voyemu.
- `.local/build/assets/SHA256SUMS` replaces `VOYEMU_LOCAL_ASSETS` for locally built assets. `build` records only the listed assets it uses, including cached native components, and keeps existing pins on upgrade. `check` reports `ASSET_UNPUBLISHED` for these machines. See [local assets](docs/dev/ci.md#installing-release-assets).

### Known limitations

- Voyemu does not emulate the manufacturer’s [cloud services](docs/how/cloud.md) or provide an account.
- Free 6.11.1 and 7.3.1 are the only Free profiles on Android 11 in beta7. Support for Free Sport RC7.1 is deferred.
- Passion 2.1.4.80: only multimedia is available. Cluster support is deferred.
- The multimedia uses an Android system from the Google SDK with OEM apps, not the full system of the car. Voyemu adds code to the Android framework to read the UI.
- Free 6.0.3: pinyin and handwriting input, online media sources, CarPlay, the tuner, child space, HiSight, QingPlay, TSP, firmware updates and the media provider do not work. Playback volume resets to zero after a cold boot or checkpoint restore.
- The Free phone scenario uses a synthetic peer; a real phone cannot connect. The Passion phone scenario accepts only `+7` followed by ten digits.
- The second and rear Android screens can get different display IDs after a reboot.
- On Free profiles, Voyemu replaces some OEM car services with its own, including vehicle inputs and power control.
- `session.ui` can be incomplete and still includes windows that another window fully covers.
- Passion: Voyemu uses root ADB for preparation and control, unlike the car.
- Linux without a graphical session (X11 or Wayland): Android does not start.
- Free 6.0.3 and Free NXP RC45 ship only an ARM64 Android guest (API 28, `arm64-v8a`), with no `x86` target. Android Emulator 37.3.10 on Linux and Windows x86_64 cannot run this guest. This is an Android limitation, independent of the QNX cluster.
- Free 7.3.1 with the original Navi app requires a clean machine. Upgrading existing user data in place is not supported. Preparation for `x86` stops with `ORIGINAL_NAVI_EGL`.
- Windows does not support Passion or delivery of machine packages through `prepared_packages`.
- Free 6.11.1 and 7.3.1: support for the ARM64 QNX cluster on x64 hosts is incomplete. On Linux the cluster can fail to boot and `build` can hang during cold boot verification. For Free 6.11.1, use `--cluster=off` for multimedia alone.

### Known issues

- Free NXP RC45: the left drawer on the main display is empty. The Edit button does not open the editor.
- Passion: some displayed values can differ from the car’s, and head-up display (HUD) support is incomplete. SystemUI can fail, and startup on `x86` can time out.
- The navigation map is not shown on the cluster.
- Free 7.3.1: `session.ui` can return `TREE_REJECTED` instead of the UI tree.
- Free 6.11.1 and 7.3.1: the audio analysis service can crash during startup. Selecting a source with the steering-wheel button may have no effect.
- Free 7.3.1: the volume slider may stay unchanged when steering-wheel buttons adjust the Android volume.
- Starting Android can connect to or start the host’s local ADB server on port 5037.

### Verification gaps

- The full CTest suite has not passed for this version.
- On Macs with Apple silicon, simultaneous operation of Android and the cluster on Free 6.0.3, 6.11.1 and 7.3.1 was tested on earlier builds.
- In-place Android upgrades on Free NXP RC45 and Free 6.0.3 were verified only on earlier builds.
- Free 6.11.1 and 7.3.1: playback volume after startup, hiding Launcher3 and Quick Search Box, and navigation bar visibility on the second screen remain unverified. On Free 7.3.1, how UserCenter reads activation status is also unverified.
- Free 6.11.1: saving the sound balance and audible media playback have not been verified.
- Linux and Windows verification is incomplete, including the cluster on Windows x64. Starting a copied machine with all enabled guests in a clean installation on a compatible host remains unverified.

## Planned for beta8

These are goals, not beta7 features or guaranteed outcomes for beta8. See [Known issues in beta7](#known-issues).

- Prepare the Free Sport+ RC13.1 and RC1 profiles. Neither is ready yet.
- Test multimedia startup on Android 9 with `--target=x86` separately for Free 6.0.3 and Free NXP RC45.
- Prototype the navigation map on the Free 6.0.3 cluster.
- Check that Android display IDs stay stable across boots and improve how `session.ui` reports visible elements.
- Test the OEM phone app with an emulated Bluetooth controller.
- Test OEM services with emulated MCU and CAN, and investigate using the car’s Android system instead of the SDK image.
- Improve how Voyemu detects QNX boot failures. Separately, investigate `ORIGINAL_NAVI_EGL` when preparing navigation for Free 7.3.1 on `x86`.
- Strengthen checks on kernel source archives before caching them and verify release packages for all three platforms.

## 1.0.0-beta6 — 2026-12-03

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

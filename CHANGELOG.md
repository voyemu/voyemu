# Changelog

English | [Русский](CHANGELOG.ru.md) | [README](README.md)

## 1.0.0-beta8 — 2026-12-31

### Highlights in beta8

- One command prepares a new machine. You can save the OEM files as a separate kit and reuse it on another computer.
- Voyemu prevents two installations from writing to the same machine at once and no longer replaces missing disks with empty ones.
- Android apps have internet access by default, even after a checkpoint restore.
- On Linux, multimedia can now run in the background without a graphical session.

#### What works

This table describes profile support in beta8. Not every combination of OS and architecture has been tested.

| Model and version | Multimedia | Instrument cluster | Important limitations |
| --- | --- | --- | --- |
| Free NXP RC45 | Works | Unavailable | Android 9 is ARM64 only. It does not run on Linux or Windows x64. |
| Free 6.0.3 | Works | Works | Android 9 is ARM64 only. Multimedia does not run on Linux or Windows x64. |
| Free 6.11.1 | Works | Limited | The cluster may fail to boot on x64. Use `--cluster=off` for multimedia alone. The cluster does not show the Baidu map. |
| Free 7.3.1 | Limited | Limited | Preparation for `x86` may stop with `ORIGINAL_NAVI_EGL`. The cluster may fail to boot on x64. The cluster does not show the Baidu map. |
| Free Sport+ RC7.1, RC13.1 and RC1 | Experimental | Unavailable | Preparation requires `--cluster=off`. |
| Passion 2.1.4.80 | Works | Experimental | Windows is unsupported. Startup may time out on `x86`. Preparation with `--source` is unconfirmed for both `arm` and `x86`. |

### Upgrading from beta7

1. Run `voyemu deps` to update Android Emulator to 37.4.4.
2. Start a prepared machine as before with `voyemu start MACHINE_PATH`. Add `--network=no` to run without internet access.

For a new machine, choose one command instead of running `fetch` followed by `build`. Use the firmware profile name for `PROFILE` and an unused machine name for `NAME`.

- `voyemu build PROFILE machines/NAME --source=FILE` — specify the path to the firmware archive.
- `voyemu build PROFILE machines/NAME --source=DIR` — specify the profile kit directory or the root of the kit library.
- `voyemu build PROFILE machines/NAME --source=adb` — read the OEM files from the only vehicle authorized in ADB.

### Running Voyemu

- Android uses outbound NAT via SLIRP for internet access. It does not isolate the guest from the host or LAN. `--network=no` disables internet access but not communication between guests. The network setting applies to one launch. Repeating `start` leaves it unchanged. Check the mode with `status` and change it with `restart --network=yes` or `restart --network=no`. In the API, `session.restart` keeps the mode: to change it, use `session.stop` followed by `session.start` with the `network` field.
- Android sessions no longer register the emulator with the host ADB server on port 5037 or start that server. To connect manually, copy the `adb connect` command shown by `voyemu start` or `voyemu status`. This does not affect vehicle imports over ADB.
- On Linux, `--background` no longer needs an X11 or Wayland display server. The SDK still needs the X11 libraries, and `gpuMode: host` requires a working Vulkan driver.
- On a machine with both subsystems, `start --multimedia=off` opens the cluster in the built-in window without a separate QNX viewer.
- If you move a machine and start it from another Voyemu installation, the cluster uses that installation’s launcher and ANGLE graphics libraries. It no longer needs the paths to the launcher and libraries in the old installation.
- On Windows, QEMU arguments, its environment and session files now preserve non-ASCII paths, including Cyrillic characters.
- When preparing startup video, Voyemu distinguishes a missing host H.264 decoder from a library load or decoding failure.

### Protecting and recovering machine data

- Two installations cannot start the same machine at once. While the machine is in use, Voyemu blocks in-place upgrades, disk snapshots and restores. After a verified stop, a new automation client can start a session without the previous owner’s ID.
- After an interrupted `machine snapshot` or `machine restore`, Voyemu checks which temporary files belong to the operation before removing them or replacing disks. If a previously configured machine has lost writable Android disks, startup stops instead of creating empty disks.
- Before saving an Android checkpoint, Voyemu checks free space on the destination volume, even if the machine disks are on a different volume.
- If the connection to the supervisor closes during `stop`, Voyemu checks the final session record and resource release instead of resending the command. On macOS and Linux, `session.stop` checks ownership and process records with both locks held once the supervisor can no longer change them.

### Multimedia

- If Voyemu cannot confirm a USB drive connection or removal, the button shows `?`. Pressing it checks the state instead of blindly toggling it. Stale events and events from other devices no longer change the drive state.

#### Free 6.11.1 and 7.3.1

- Free 7.3.1: the initial synthetic VIN in NVRAM has been corrected. If the emulator cannot provide 4× MSAA for the map, Android retries without multisampling. The original Baidu Navi APK stays unchanged.
- Free 6.11.1: Baidu Maps gets the vehicle type from NVRAM key 43 through `QGAPI.jar` and the `qg.canbus` service. This fixes that read alone, not application startup as a whole.
- Ivoka silences the first service notification during Android boot and updates to that notification. When the service starts again after boot, it uses the usual notification settings.

#### Passion 2.1.4.80

- Duplicate class names in separate original MonzaDVR DEX files no longer cause `DEX_CLASS_COLLISION` during multimedia preparation. Voyemu still rejects conflicts involving added classes ([#53](https://github.com/voyemu/voyemu/pull/53)).
- When several back cameras qualify for the DVR, it reports no camera instead of picking one arbitrarily. The ordinary virtual camera works as before.

### Instrument cluster

- During QNX cold boot verification, Voyemu reports an IFS2 load failure without waiting for a timeout. After a cluster restart, a frame from the previous boot no longer counts as evidence of readiness.

#### Free 6.11.1 and 7.3.1

- During preparation, Voyemu reads the navigation video input from `hmimgr.conf` in the pinned QNX image. Preparation stops if the required surface is missing. Frames come from a private Android display, not a screenshot of the primary screen.
- Voyemu discards incomplete frames and checks that the cluster request and Android session are still current. A duplicate readiness reply invalidates the confirmation, but a delayed close without data from the old port no longer cancels the new request.

### Automation and diagnostics

#### Commands and API

- If `vehicle.set` or `multimedia.power` fails after it may have taken effect, the API returns `outcome: unknown`. Check the state and look up the receipt with `operation.get` instead of repeating the action.
- `multimedia.phone.call_log` replaces the synthetic phone’s call log. Pass up to 16 `{number, direction, date_epoch_ms}` records in `payload.entries` or an empty list to clear it. `multimedia.phone.state` reports phone capabilities in `data.capabilities` and `info` in `phone.capabilities`. Older `voyemu-phone-peer.json` files without `call_log` are no longer accepted.
- When clients start different machines in the same installation at once, `session.start` waits up to three seconds for the shared lock. If it is still busy, the operation returns `TEST_BUSY` with `outcome: not_started`.
- A late steering wheel button release no longer ends a newer press.
- On argument or request parsing errors, `voyemu test` returns JSON and exit code `4` even when `--lang` comes before `test`.
- The command log and `--verbose` show the operation type and measurements instead of the full command line and child process output. The API masks known session secrets and, in receipts after a stop, free-form diagnostics. [Local logs](docs/how/logs.md) may still contain private data.
- To trace navigation, pass `"navigation": true` to `cluster.ipk.history`. With `status: observed`, the response includes a separate log of requests and replies, Android window and layer details, and the list of emulator display channels when available.

#### Free with Android 11

- `session.ui` excludes windows that Android marks as fully obscured. If window visibility or the assignment of an additional display changes during a read, Voyemu rejects the stale tree.

#### Passion 2.1.4.80

- Voyemu checks that both Android displays are on in the current boot before sending a gesture. The [`session.wait` predicate](docs/how/api.md) `android.displays_on` waits for fresh confirmation without turning on the displays or sending input.

### Preparing machines and sharing OEM inputs

- `build` and `export` require one explicit [source](docs/how/preparation.md#--source). Both commands accept firmware archives or read OEM files from a vehicle. Only `build` also accepts an existing kit. The environment, cache and other profiles cannot override it. `fetch` only reports its replacement and imports nothing.
- Replace `--serial` with `--source=SERIAL` or `--source=IP:PORT`. With `--source=adb`, Voyemu lists the choices if several devices are authorized. Use `--source=./kit` for a local path: without `./`, a missing `kit` directory can be mistaken for a serial number.
- If `build` stops while saving a new machine, it reports whether the final directory exists and whether verification succeeded. If verification failed, keep the machine and run `voyemu check MACHINE_PATH`.
- `voyemu export PROFILE --source=FILE --output=ROOT` creates a portable kit in a new `ROOT/PROFILE` directory. `ROOT` must exist. `build` verifies the kit and reads it in place without copying it. Both commands remove only their own temporary imports.
- `deps` checks SDK tools and base images for the selected build target before reuse. After an interrupted SDK replacement, it checks the old and new installations. Incomplete downloads and extractions no longer appear under the final cache key. `--offline` prevents vehicle imports and dependency downloads, including ext4 helpers.
- A kit for an Android 9 profile without an `id` now passes the profile name check. The path to a kit may pass through a symbolic link, but links inside its OEM input directory are still rejected. Files derived from the SDK are cached separately for each recipe and its output pins.
- After an SDK update, Voyemu checks the cluster’s ANGLE libraries against the installed emulator. It checks reused QNX images against the OEM inputs and cold boot results. It rejects QNX6 superblock copies with inconsistent filesystem geometry.

### For developers

- With `VOYEMU_UPGRADE_PUBLISHED_ONLY=1`, Voyemu rejects an in-place upgrade before modifying the machine if it would retain unpublished assets (`ASSET_UNPUBLISHED`). Reusing a cached UI observer now also requires a match with the pinned `android-java` archive.
- `pre-push` runs Error Prone alongside the project checks. The new `trusted-assets shadow FULL_SHA` checks published assets against local receipts. It does not publish assets or replace the `assets` workflow.
- In builds without a release date, About shows only the version and `info` omits `release_date`.

### Limitations carried over from beta7

#### General limitations

- On Linux, windowed sessions require X11 or Wayland.
- On Windows, you cannot install packages from the machine’s `prepared_packages` list into Android.
- Voyemu does not emulate the manufacturer’s [cloud services](docs/how/cloud.md) or provide an account.
- OEM multimedia apps run on Android from the Google SDK, not the full system from the car. Voyemu modifies Android system code to read the interface.
- After a reboot, Android can assign different IDs to the secondary and rear-seat screens.
- `session.ui` may omit some elements. Fully covered windows can remain in the response if Android does not mark them as obscured.

#### Free

- Free 6.0.3 and Free NXP RC45: Android 9 is available only for ARM64 (API 28, `arm64-v8a`), with no `x86` target. On Linux and Windows `x86_64` hosts, Android Emulator 37.4.4 cannot run this guest even without the QNX cluster.
- In the Free phone scenario, Voyemu simulates the other party. A real phone cannot connect.
- On Free profiles, Voyemu replaces some OEM services. For example, it handles vehicle signals and controls power.

#### Free NXP RC45

- Only multimedia is available.

#### Free 6.0.3

- Handwriting and pinyin input, CarPlay, the tuner, child space, HiSight and QingPlay do not work. Online media sources, the media provider, TSP telematics services and firmware updates are unavailable.
- Playback volume resets to zero after a cold boot or checkpoint restore.

#### Free 6.11.1 and 7.3.1

- The ARM64 QNX cluster does not always work on x64 hosts. On Linux, the cluster may fail to boot and `build` may hang during the cold boot check. For Free 6.11.1, use `--cluster=off` to prepare multimedia alone.
- An upgrade with `--force` keeps the Android disk with the existing OEM navigation data. To use the navigation data from an updated profile, keep the existing machine and prepare a new one under a different name. On Free 7.3.1 for `x86`, the navigation graphics check can stop preparation with `ORIGINAL_NAVI_EGL`.
- If Ivoka cannot read the Android boot counter or persist its state, it cannot guarantee that it will silence the notification only once per boot across service restarts.

#### Free Sport+

- Free Sport+ RC7.1, RC1 and RC13.1: multimedia is experimental. The cluster is unavailable. Prepare the machine with `--cluster=off`.

#### Passion 2.1.4.80

- Windows does not support Passion 2.1.4.80.
- The cluster is experimental.
- Phone numbers must start with `+7` followed by ten digits.
- On Passion, Voyemu uses ADB with root privileges to prepare and control the machine. ADB does not have these privileges in the car.

### Known issues carried over from beta7

#### Free NXP RC45

- The left drawer on the main screen is empty. The Edit button does not open the editor.

#### Free 6.11.1 and 7.3.1

- On Free 6.11.1 and 7.3.1, the OEM Baidu navigation map is not shown on the instrument cluster.
- The audio analysis service can crash at startup. The steering-wheel button does not always switch audio sources.
- The side drawers may not open and their edge indicators may be missing.
- Free 7.3.1: the steering-wheel buttons change the Android volume, but the slider may stay in place.
- Free 7.3.1: `session.ui` sometimes returns `TREE_REJECTED` instead of the UI tree. This means Android could not confirm that the tree was current.

#### Passion 2.1.4.80

- Some readings may differ from those in the car. Head-up display (HUD) support is incomplete. The Android system interface (SystemUI) may crash. On `x86`, startup may time out.

## 1.0.0-beta7 — 2026-12-16

### Profile support

| Status | Profiles |
| --- | --- |
| Tested and working | Free 6.0.3 — full profile: Android ARM64 and the QNX instrument cluster |
| Partially working | Free 6.11.1 and 7.3.1 |
| No instrument cluster | Free NXP RC45 and Passion 2.1.4.80 |
| Not working | Free Sport RC7.1; Free Sport+ RC1 and RC13.1 — the full profile does not work, multimedia is experimental and the instrument cluster is unavailable |

Limitations for x64 hosts and `x86` guests are listed below.

### Upgrading from beta6

1. Run `voyemu deps`. It replaces the Android SDK from beta6 and installs Android Emulator 37.3.10.
2. For each profile used in beta6 that is available in beta7, [import the original firmware archive](docs/how/preparation.md#fetch) again with `voyemu fetch PROFILE --source=FILE`. The list of required files has changed. If `fetch` rejects an earlier import, move its directory aside and retry.
3. Prepare new machines with `voyemu build PROFILE MACHINE`. The beta6 cluster configuration is incompatible with beta7 (`MACHINE_OUTDATED`). Apps, settings and files stay in the old machine and do not transfer to the new directory.
4. Update clients that read the interface with `session.ui` for the [response field changes](#api).

### Machine snapshots

Snapshots can now save and restore apps, settings and files on a machine with both multimedia (Android) and a cluster (QNX). Stop the machine first.

- `voyemu machine snapshot MACHINE_PATH --name NAME` saves copies of the writable disks in `.local/snapshots/`.
- `voyemu machine restore MACHINE_PATH --name NAME` replaces the current disks with the saved copies. Changes made since the snapshot are lost. The machine configuration must still match the snapshot.

A [disk snapshot](docs/how/launch.md#machine-disk-snapshots) does not include guest RAM or the vehicle scenario. The first start of both Android and QNX after a restore is a cold boot.

### Profiles

- Free 6.0.3 and Free NXP RC45: [replacing the Android system](docs/how/profiles-machines.md#android-system-generations) without losing data now works on Android 9 (API 28) too. Stop a compatible machine and run `voyemu build PROFILE MACHINE --force --cluster=off`. The command keeps the writable disks and any existing cluster. The previous system stays on disk.
- Free NXP RC45: when importing from a vehicle, `fetch` now records how multimedia connects to the cluster. This read-only operation neither changes the profile nor adds a cluster to the machine.

### Closer to the car

- Passion 2.1.4.80: the OEM keyboard opens on the screen with the active text field, including the passenger screen.
- Passion: notifications from the OEM Music, Video and Camera apps now play a sound.
- The simulated phone on Free profiles no longer has built-in contacts. Set contacts with `multimedia.phone.configure`. Numbers take 3 to 20 digits with an optional leading `+`.
- On Free profiles, apps get device information from the firmware. On Free NXP RC45, Free 6.11.1 and 7.3.1, the firmware also sets the system language. On Passion, apps can read the car model and the firmware version shown to the driver.
- All profiles use the car’s SELinux security rules with additions for the emulator.
- Free profiles include the OEM `busybox` utilities. On Free 6.0.3, the OEM `qvm_telnetd` service provides a root shell inside the guest.

### API

- The `session.ui` tree no longer includes hidden windows and views or those Android has not drawn.
- `clipped_bounds` shows the bounds of a view after clipping by its parents, window and screen. A fully clipped view, such as a list row scrolled off screen, stays in the tree with empty `clipped_bounds` and `visible: false`.
- The response no longer includes `visible`, `has_surface`, `drawn` or `view_visible` for windows, or `view_visibility` or `shown` for nodes. The occlusion flag no longer takes the value `window_hidden`. See [visible windows and nodes](docs/how/api.md#visible-windows-and-nodes).
- Changes on another screen no longer interrupt a read. If the current screen changes size, rotation or pixel density, `session.ui` retries the read. If only one of two screens can be read, the response includes its tree and an `error_code` for the other screen.

### Fixes

- Free 6.11.1: sound settings no longer crash when the audio service returns incomplete balance data.
- Free 6.0.3: setting the wallpaper no longer interrupts machine preparation. The OEM analytics service no longer crashes when reading the system version.
- After an Android 9 update, the selected system now starts instead of the original image.
- When reading CAN bus signals, Voyemu uses the observer information for the selected Android system. This information changes with the system, not with package-only updates.
- `build` stops preparation if the CAN observer does not match the profile or the OEM navigation app comes from the wrong source for the selected build target.
- On Windows, `fetch` unpacks zstd-compressed firmware archives without a separate library.
- `deps` and `build` no longer reject `platform-tools/package.xml` from another Android SDK version if it correctly describes the installed Platform Tools.
- On macOS and Linux, Voyemu refreshes an outdated link to the installed QNX engine without interrupting cluster preparation.
- In Android, `setenforce 0` switches SELinux to Permissive without breaking communication between Android and QNX.

### For developers

- For Android Emulator 37.3.10, `gpuMode` selects the graphics mode: `auto`, `host`, `software`, `lavapipe`, `swiftshader` or `swangle`. Replace `auto-no-window`, `guest` and `swiftshader_indirect` in profiles. Voyemu no longer accepts these values.
- List [locally built assets](docs/dev/ci.md#installing-release-assets) in `.local/build/assets/SHA256SUMS` instead of using the `VOYEMU_LOCAL_ASSETS` variable. `build` records only the listed assets it uses, including cached native components. On upgrade it keeps the pins for unchanged components.
- If a machine uses local assets, `check` rejects it with `ASSET_UNPUBLISHED`. Only machines prepared with published assets are portable.

### Known limitations

- Free 6.11.1 and 7.3.1 are the only Free profiles available on Android 11. Support for Free Sport RC7.1 is deferred.
- Passion 2.1.4.80: only multimedia is available. Cluster support is deferred.
- Free 6.0.3 and Free NXP RC45: Android 9 is available only for ARM64 (API 28, `arm64-v8a`), with no `x86` target. On Linux and Windows `x86_64` hosts, Android Emulator 37.3.10 cannot run this guest even without the QNX cluster.
- Free 7.3.1 with the OEM Navi app requires a clean machine. An in-place upgrade cannot preserve user data. For `x86`, preparation stops at the Navi graphics check with `ORIGINAL_NAVI_EGL`.
- Free 6.11.1 and 7.3.1: the ARM64 QNX cluster does not always work on x64 hosts. On Linux, the cluster may fail to boot and `build` may hang during the cold boot check. For Free 6.11.1, use `--cluster=off` to prepare multimedia alone.
- On Linux, Android needs an X11 or Wayland graphical session to start.
- Windows does not support Passion or installing packages from the machine’s `prepared_packages` list into Android.
- Voyemu does not emulate the manufacturer’s [cloud services](docs/how/cloud.md) or provide an account.
- Free 6.0.3: handwriting and pinyin input, CarPlay, the tuner, child space, HiSight and QingPlay do not work. Online media sources, the media provider, TSP telematics services and firmware updates are unavailable.
- Free 6.0.3: playback volume resets to zero after a cold boot or checkpoint restore.
- In the Free phone scenario, Voyemu simulates the other party. A real phone cannot connect. Passion accepts only numbers with ten digits after `+7`.
- After a reboot, Android can assign different IDs to the secondary and rear-seat screens.
- `session.ui` may omit some elements and still return windows completely covered by other windows.
- OEM multimedia apps run on Android from the Google SDK, not the full system from the car. Voyemu modifies Android system code to read the interface.
- On Free profiles, Voyemu replaces some OEM services. For example, it handles vehicle signals and controls power.
- On Passion, Voyemu uses ADB with root privileges to prepare and control the machine. ADB does not have these privileges in the car.

### Known issues

- Free 6.11.1 and 7.3.1: the side drawers do not work.
- Free NXP RC45: the left drawer on the main screen is empty. The Edit button does not open the editor.
- The navigation map does not appear on the cluster.
- Free 6.11.1 and 7.3.1: the audio analysis service can crash at startup. The steering-wheel button does not always switch audio sources.
- Free 7.3.1: the steering-wheel buttons change the Android volume, but the slider may stay in place.
- Free 7.3.1: `session.ui` sometimes returns `TREE_REJECTED` instead of the UI tree. This means Android could not confirm that the tree was current.
- Passion: some readings may differ from those in the car. Head-up display (HUD) support is incomplete. The Android system interface (SystemUI) may crash. On `x86`, startup may time out.
- When starting Android, Voyemu may connect to or start the host’s local ADB server on port 5037.

## Future plans

Plans may change. Items marked “Under consideration” are still being explored. See also [known issues](#known-issues).

### Navigation

- Free 6.11.1 and 7.3.1 on Android (`arm` and `x86`): show a Baidu map behind the cluster gauges with route guidance. Switch between a compact map, a full-screen map and the regular instruments.
- **Under consideration:** the same cluster map modes on Free 6.0.3 with PateoNavi guidance.

### Profiles and clusters

- Free Sport+ RC13.1 and RC1: run multimedia and keep settings between sessions.

**Under consideration:**

- Free Sport+ RC13.1 and RC1: a cluster with switchable themes.
- Free 6.0.3 and Free NXP RC45: Android 9 multimedia with `--target=x86`.
- Passion 2.1.4.80: the OEM cluster with live readings and data that persists across cold boots.
- Free Sport RC7.1: a cluster that responds to vehicle signals and retains its data.

### Screens and interface

- Keep Android screen roles and IDs across restarts and checkpoint restores. Accept input and take screenshots immediately after a restore.
- In `session.ui`, avoid marking hidden, undrawn or fully obscured elements as visible.
- On Free, read the interface with standard Android tools. Leave Passion unchanged.
- **Under consideration:** faster UI reads without changing the `session.ui` API.

### Car systems

- Free on Android 11: update cluster readings in response to signals from the vehicle controller (MCU).

**Under consideration:**

- Free: let OEM apps read controller and CAN bus signals, subscribe to changes and keep settings across cold boots.
- OEM power management and key handling.
- OEM control over which app gets priority for audio playback, and TBox telematics without external connections.
- Passion: let OEM apps subscribe to vehicle signals without external connections.

### Connectivity and multimedia

- Ethernet between Android and QNX. A virtual Wi-Fi access point for communication with a local device, isolated from the host and LAN.
- View simulated video from the OEM cameras and record it with the OEM video recorder in supported modes. Each camera keeps its ID and role.
- Connect and eject a virtual USB drive. Let OEM apps automatically discover and play media files.
- **Under consideration:** Bluetooth phone pairing, contact downloads via PBAP and a simulated incoming call without voice. Answer and end the call with the OEM buttons.

### Startup and performance

- Reduce CPU use by the QNX cluster without sacrificing smoothness or responsiveness.
- Show why QNX failed to start during machine preparation. Avoid reporting slow boots, cancellations or restarts as failures.
- Passion: prepare files, wallpaper and settings before startup without root privileges or weaker SELinux protections.

**Under consideration:**

- Boot the OEM Android system instead of the SDK image on Free 6.0.3 (ARM32 and ARM64) and Free NXP RC45. For Free and Passion on Android 11, boot the OEM ARM system on `x86_64` hosts.
- Linux: run Android without X11 or Wayland and explain why graphics are unavailable if rendering fails.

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

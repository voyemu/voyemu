# passion-11-russian-20260403-2.1.4.80

The Russian Voyah Passion firmware 2.1.4.80 of 3 April 2026 on Android 11. Multimedia is supported, the cluster is experimental.

The profile declares two [build targets](../how/profiles-machines.md#build-targets) that use the same H53 firmware originals and shared recipes.

## Guests

| Target | Android ABI | Emulator | Cluster |
| --- | --- | --- | --- |
| `arm` | `arm64-v8a` | 2048 MiB, 4 cores | QNX, experimental |
| `x86` | `x86_64` | 4096 MiB, 4 cores | QNX, experimental |

Both targets use API 30 and the `passion-2024` steering wheel. Both report the car's model and firmware display ID from `/system/build.prop`. As in the car, `persist.audio.matrix.parse=csv` there makes CarAudio arbitrate audio focus with the car's `/vendor/etc/audio_arbitration.csv`. They also set `persist.bluetooth.bluetooth_audio_hal.disabled=true` there. The car's audio policy routes A2DP through the legacy `a2dp` module, while the Android 11 audio service of the emulator also registers the AOSP Bluetooth audio provider, which would move the A2DP stream to a module the policy does not declare.

The shared recipe uses the OEM CarService, MegaConfig and vehicle audio settings. The native inputs match the guest ABI. ARM uses AudioControl, the default vehicle HAL and car watchdog from the imported firmware. The Android 11 passthrough audio service opens the AOSP `caremu` driver for the primary device and its BUS outputs. Both targets install that driver as `audio.primary.goldfish`, the primary module that the emulator base selects through `ro.hardware.audio.primary`. The ARM base image already provides the audio HAL implementation libraries. The SDK Ranchu service uses its own primary device and has no BUS support. For its native link checks, preparation reads `libc`, `libm` and `libdl` directly from the pinned SDK Runtime APEX. The pinned Android Automotive API 30 SDK image, revision 2, supplies the x86 native inputs and the emulator audio configuration for both targets. `build` also derives the API 30 adaptations and the MegaConfig class library from the pinned inputs. Both targets require a Java helper whose pin declares `sdkCompanionInputs: true`.

The native audio policy keeps one RENDER mix for each device type and address. When CarAudio registers a mix for a BUS or A2DP address that already has one, preparation of both targets makes the SDK `AudioService` drop the earlier mix for that address before it registers the new set. Both targets prepare the same pinned SDK `services.jar`, so they share one pin of the adapted class file, `carAudio.sdkHookDexSha256`.

## Keyboard

Both Android targets import `H53_VoyahInputMethod.apk`, `libjni_pinyinime.so` and `libdwEngineHw.so` from the firmware. Preparation keeps the original library paths and includes the ARM32 libraries in the APK so Android can select the ABI when scanning packages. The x86 target uses Native Bridge for these libraries.

The manifest declares the shared framework libraries used by the other vehicle apps. In particular, the keyboard needs `MegaTaskStackListener` from `voyemu.mega` when an editor gains focus. The keyboard DEX is unchanged.

The car enables the local input method on the passenger display by physical port. The SDK guest uses the stable unique ID of its second display in `/vendor/etc/display_settings.xml`. This lets Android show the keyboard on the same display as the editor.

At boot Android binds the multi-client manager to `com.voyah.multiclientinputmethod/.MultiClientInputMethod`. As on the car, setting `voyah_enable_multi_client_ime` to 1 in the secure settings of user 0 selects the ordinary input manager on the next boot. A missing setting or a value of 0 selects the car keyboard.

## x86 target

The `x86` target runs the multimedia in an x86_64 guest with hardware acceleration on a host with an x86_64 processor; the pinned Android Emulator boots it on no other host, see [guests](../how/guests.md). It uses the x86_64 image of the `passion` [development kernel](../how/components.md#development-kernels), `kernel-passion-x86_64`. Preparation checks the two OEM home screens and their Android Binder services. This target includes the [Voyemu MCU adapter](../how/vehicle.md#passion-multimedia-vehicle-input) for the battery state of charge and other vehicle inputs, and separate power control for each multimedia display.

Android plays sound through the host audio output, see [audio](../how/launch.md#audio).

The target uses API 30 `default` x86_64 r11 and prepares it like the `arm` target on its running guest. The first-stage mount of r11 verifies the vbmeta chain, so the machine boots with its own boot parameters, and dm-verity stays off; see [preparation](../how/preparation.md#build). The ARM code of the firmware runs through the pinned Native Bridge from Google APIs r16: `MonzaCarService` needs its ARM64 JNI library to register the service that both OEM home screens use. See [profiles as sources, machines as results](../why/profiles-machines.md).

The two OEM home activities share an Android process. On x86, preparation adapts the legacy resume policy so the first activity stays resumed when focus moves to the second. Preparing this target requires a pinned [Java helper](../dev/ci.md#the-java-helper-asset) that declares `legacyActivityResume: true`. A pin without that capability stops artifact preparation with `JAVA_HELPER_ASSET_MISSING`.

The x86 target uses the original CarAudio service for per-UID audio zones. The r11 audio policy normally reapplies every active output patch after a UID affinity change. Each reapplication waits for part of the output latency, and the waits add up across BUS and Bluetooth outputs. During guest preparation, the target adapts the pinned SDK library so affinity changes reuse existing patches when their devices are unchanged. New or changed routes and audio-policy checks still run. Preparation checks the original SHA-256, the exact instruction bytes, the installed SHA-256 and the file after a cold boot.

### Prepare and run

[Build the launcher from source](../dev/build.md) with the pinned Linux build tools, including JDK 25. Run the commands from the checkout root in a hardware-accelerated graphical session with access to `/dev/kvm` and the GPU render device. The SDK Emulator needs the Qt/X11 runtime libraries, including `libxkbfile.so.1`, `libSM.so.6` and `libICE.so.6`.

Use the local path to `OIB_8155_H53Y3632802AW.zip`. On an x86_64 host `x86` is the default target, and the machine goes to `machines/PROFILE`.

```sh
profile=passion-11-russian-20260403-2.1.4.80
firmware=/path/to/OIB_8155_H53Y3632802AW.zip
machine=machines/${profile}

./voyemu deps "$profile"
./voyemu fetch "$profile" --source="$firmware"
./voyemu build "$profile"
./voyemu check "$machine"
./voyemu start "$machine"
./voyemu status "$machine"
```

Repeat `status` to watch Android boot. Stop the session when finished. The machine directory and its writable disks remain available for the next start.

```sh
./voyemu stop "$machine"
```

## OEM inputs

Import the pinned firmware archive `OIB_8155_H53Y3632802AW.zip` from a local path. `fetch` reads the OTA package inside it and extracts the shared OEM inputs for both targets. The inner TGZ can also be supplied directly under the filename in the update manifest. The command verifies its byte count and SHA-256. If you already unpacked the TGZ, point [`fetch --source`](../how/preparation.md#fetch) at its `otaPack` directory, with `system_1.img` through `system_18.img`, `vendor_1.img` through `vendor_29.img`, and the five QNX images declared in `profile-qnx.json`. The Android machine installs the SELinux files of the system, system_ext, product and vendor partitions unchanged, as in the vehicle.

When updating an existing import, move `.local/profiles/passion-11-russian-20260403-2.1.4.80` aside and rerun `fetch` with the original archive. The keyboard, audio and SELinux files change the receipt for the import. Use a new machine directory if you want to keep running the previous machine.

The `arm` target follows the [common preparation steps](../how/preparation.md). On Apple Silicon it is the default target, and the machine goes to `machines/passion-11-russian-20260403-2.1.4.80`. The pinned Android Emulator does not boot it on a host with an x86_64 processor. `--cluster=off` prepares only multimedia.

```sh
./voyemu build passion-11-russian-20260403-2.1.4.80 --cluster=off
```

## Notes

A multimedia-only `build --force` into an existing stopped machine updates its Android system and keeps the writable disks. See [preparation](../how/preparation.md).

The application list shows the nine tiles of the vehicle in its order: Vehicle, Bluetooth Phone, Scenes, 360 View, Drive Recorder, Camera, Photos, Music and Video. Each tile opens the OEM application of the firmware: `com.voyah.scenemode` for Scenes, `com.mega.dvr` for Drive Recorder and `com.voyah.gallery` for Photos among them. Photos and Scenes run with the system rights they have in the vehicle, so Photos reads the photos and videos of the internal storage and of the USB drives. Drive Recorder shows the virtual camera, see [Passion Drive Recorder](../how/camera.md#passion-drive-recorder).

At power-on the window plays the three OEM startup videos of `ifs_video.img` inside `ifs2_la.img` together, as the vehicle does: `proc/boot/startup_video_screen_2.mp4` on the primary screen and `proc/boot/startup_video_screen_3.mp4` on the secondary screen for up to 5 s, and `proc/boot/startup_video_screen_0.mp4` in the cluster area for up to 3 s when the window shows the cluster; no separate import is needed. After its video the primary screen shows the OEM boot animation until Android is ready. The profile imports only the boot animation of the primary screen, so the secondary screen stays black after its video, see [the window](../how/window.md#startup-screen).

The vehicle has a fourth screen, 1280×720: the second QNX screen, with the screen role `hud`. The [screens window](../how/window.md#screens) shows it with its OEM startup video `proc/boot/startup_video_screen_1.mp4` for up to 3 s, then black, because the QNX output to this screen is not emulated yet.

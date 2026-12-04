# free-11-russian-20260318-rc1

Experimental profile. End-to-end factory and cold-boot acceptance is pending.

The Russian firmware Free Sport+ 2026-03-18 RC1 on Android 11. The profile takes the OEM originals from the firmware update archive. The archive holds the QNX images too, but the profile does not prepare the cluster yet, so it builds without the cluster.

## Guests

| Item | Value |
| --- | --- |
| Android | 11, API 30, arm64 or x86_64 system image, see [build targets](#build-targets) |
| Emulator memory | 4096 MiB |
| Cluster | None |
| Steering wheel | `free-2024` |
| Development kernel | `qinggan-11` |

## Build targets

The profile declares two [build targets](../how/profiles-machines.md#build-targets) that use the same OEM inputs and recipes. `build` takes the target of the host processor: `arm` on Apple Silicon, `x86` on a host with an x86_64 processor; the pinned Android Emulator boots neither on the other host, see [guests](../how/guests.md).

| Target | Android ABI | Android base | Development kernel |
| --- | --- | --- | --- |
| `arm` | `arm64-v8a` | API 30 `default` arm64 | `qinggan-11` |
| `x86` | `x86_64` | API 30 `default` x86_64 r11 | `qinggan-11` x86_64, `kernel-qinggan-11-x86_64` |

The `x86` target needs hardware acceleration and prepares the x86_64 base on its running guest like the `arm` target. The ARM code of the firmware runs through the pinned Native Bridge of the base; preparation adds the ARM64 Voyemu NVRAM runtime to the OEM VehicleAir and Video applications, which run translated, and installs the x86_64 builds of the Voyemu native components. The cluster, when the profile has one, is the same on both targets.

## OEM inputs

Import the pinned inner firmware archive `update.zip` from a local path. `fetch` extracts the Android originals declared in `profile.json` and the QNX images `hyp_la.img`, `ifs2_la.img` and `system_la.img` from it. Preparation takes the `su` rules of the Android machine from the SELinux policies of the system_ext and vendor partitions, so `su` is restricted as in the vehicle.

```sh
./voyemu deps free-11-russian-20260318-rc1
./voyemu fetch free-11-russian-20260318-rc1 --source=path/to/update.zip
./voyemu build free-11-russian-20260318-rc1
```

## Notes

The firmware fingerprint is `qti/msmnile_gvmq/msmnile_gvmq:11/RQ3A.211001.001/47:user`, security patch 2022-10-05. The profile does not import the rescue partition of the archive, so the OEM theme and the Dueros navigation application of the Chinese profiles are not part of this profile.

The machine has no cluster, so `start` runs only the multimedia, see [launch and sessions](../how/launch.md). The profile pins the QNX images of the archive and their hardware adapter; the cluster is added once a machine with it passes a cold boot. `capture.json` declares the qconn service of the cluster at `172.16.100.22:8000`, as on the other Free cars on the 8155 board, and the images `hyp_la.img`, `ifs2_la.img` and `system_la.img` from `/dev/disk/hyp_a`, `/dev/disk/ifs2_a` and `/dev/disk/system_a`. `voyemu fetch free-11-russian-20260318-rc1 --source=adb --serial SERIAL` reads them together with the Android originals, see [profiles and machines](../how/profiles-machines.md). The capture has not yet been run on an RC1 car.

The Camera tile opens the ordinary camera with a virtual camera; as in the vehicle, the application list has no DVR tile, see [camera and DVR](../how/camera.md).

The Video tile opens the OEM Video application `com.qinggan.app.video`; preparation adds to it the same pinned ARM64 libraries as to the OEM Gallery, so the application runs on ARM64 hosts without 32-bit support.

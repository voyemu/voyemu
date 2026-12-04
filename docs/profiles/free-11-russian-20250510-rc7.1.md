# free-11-russian-20250510-rc7.1

Experimental profile. End-to-end factory and cold-boot acceptance is pending.

The Russian factory firmware Free Sport+ 2025-05-10 RC7.1 on Android 11. The profile takes the OEM originals from the firmware update archive and builds without the cluster.

## Guests

| Item | Value |
| --- | --- |
| Android | 11, API 30, arm64 or x86_64 system image, see [build targets](#build-targets) |
| Emulator memory | 4096 MiB |
| Cluster | None |
| Steering wheel | `free-2024` |
| Development kernel | `qinggan-11` |

## Build targets

The profile declares the `arm` and `x86` [build targets](../how/profiles-machines.md#build-targets) of the other Free Android 11 profiles, with the same Android bases and the `qinggan-11` development kernel, see [free-11-russian-20260318-rc1](free-11-russian-20260318-rc1.md#build-targets).

## OEM inputs

Import the pinned inner firmware archive `update.zip` from a local path. `fetch` extracts the Android originals declared in `profile.json` and the QNX images `hyp_la.img`, `ifs2_la.img` and `system_la.img` from it.

```sh
./voyemu deps free-11-russian-20250510-rc7.1
./voyemu fetch free-11-russian-20250510-rc7.1 --source=path/to/update.zip
./voyemu build free-11-russian-20250510-rc7.1
```

## Notes

The firmware fingerprint is `qti/msmnile_gvmq/msmnile_gvmq:11/RQ3A.211001.001/20:user`, security patch 2022-10-05. As in the vehicle, `/system/framework` has `QGAPI.jar` and `QGMOD.jar` but no `QGVehicle.jar`, so the machine has no `QGVehicle` library either.

The machine has no cluster, so `start` runs only the multimedia, see [launch and sessions](../how/launch.md). The cluster of this firmware reads a different MCU packet from the other Free Android 11 firmware, so the profile pins only its QNX images and declares no hardware adapter yet.

# free-11-russian-20251113-rc13.1

Experimental profile. End-to-end factory and cold-boot acceptance is pending.

The Russian factory firmware Free Sport+ 2025-11-13 RC13.1 on Android 11. The profile takes the OEM originals from the firmware update archive and builds without the cluster.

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
./voyemu deps free-11-russian-20251113-rc13.1
./voyemu fetch free-11-russian-20251113-rc13.1 --source=path/to/update.zip
./voyemu build free-11-russian-20251113-rc13.1
```

## Notes

The firmware fingerprint is `qti/msmnile_gvmq/msmnile_gvmq:11/RQ3A.211001.001/659:user`, security patch 2022-10-05.

The machine has no cluster, so `start` runs only the multimedia, see [launch and sessions](../how/launch.md). The profile pins the QNX images of the archive and their hardware adapter; the cluster is added once a machine with it passes a cold boot.

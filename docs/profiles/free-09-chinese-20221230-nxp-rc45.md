# free-09-chinese-20221230-nxp-rc45

The Chinese Free firmware RC45 of 30 December 2022 for the multimedia board on NXP i.MX 8QuadMax, on Android 9. The profile is supported for the multimedia; the profile has no cluster.

## Guests

| Item | Value |
| --- | --- |
| Android | 9, API 28, arm64 system image |
| Emulator memory | 4096 MiB |
| Cluster | None |
| Steering wheel | `free-2021` with the button routes of this profile |
| Development kernel | `qinggan-09` |

## OEM inputs

Import the pinned firmware archive `update.zip` from a local path; `build --source` extracts the Android files it needs, the SELinux files of the system and vendor images among them. The Android machine installs the SELinux files of the system and vendor partitions unchanged, so `su` is restricted as in the vehicle. Prepare the machine with the multimedia only.

```sh
./voyemu deps free-09-chinese-20221230-nxp-rc45
./voyemu build free-09-chinese-20221230-nxp-rc45 --source=path/to/update.zip --cluster=off --multimedia=on
```

## Notes

The machine has no cluster, so `start` runs only the multimedia, see [launch and sessions](../how/launch.md).

The cluster has separate storage on the i.MX 8QuadMax. The update archive contains no cluster images. `build` with `--source=adb` imports Android files and runs the read-only [vehicle survey](../how/preparation.md#vehicle-survey) defined in `capture.json`. It records the network configuration, device tree, responding ports and available `h97-cluster-*` packages without adding a cluster to the machine.

The tiles HiCar, Bill and FreeBaike open the OEM applications of the firmware unchanged; without the cloud services, the phone or the network of the vehicle they show their own login, connection or error screens. What each of them cannot do without the cloud is listed in [OEM cloud services](../how/cloud.md).

The UserCenter tile and the DrivingInfo tile of the second screen open the OEM account application `com.qinggan.app.login` and the OEM driving information application `com.qinggan.app.driving`; the account application sees the network of the machine as the vehicle network, as in Free 6.0.3.

A multimedia-only `build PROFILE MACHINE_PATH --source=SOURCE --force --cluster=off` into an existing stopped machine replaces its Android system and keeps the writable disks. See [Android system generations](../how/profiles-machines.md#android-system-generations).

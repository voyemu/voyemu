# Profiles

Each page describes one published [profile](../how/profiles-machines.md): the firmware it covers, its guests, the OEM inputs the user imports and the commands that prepare a machine. OEM inputs are never part of Voyemu; the user imports them from firmware they have.

| Profile | Android | Multimedia | Cluster |
| --- | --- | --- | --- |
| [free-09-chinese-20260106-6.0.3](free-09-chinese-20260106-6.0.3.md) | 9 | Supported | Supported |
| [free-11-chinese-20250710-6.11.1](free-11-chinese-20250710-6.11.1.md) | 11 | Supported | Supported |
| [free-11-chinese-20260731-7.3.1](free-11-chinese-20260731-7.3.1.md) | 11 | Supported | Supported |
| [free-11-russian-20260318-rc1](free-11-russian-20260318-rc1.md) | 11 | Experimental | None |
| [free-11-russian-20251113-rc13.1](free-11-russian-20251113-rc13.1.md) | 11 | Experimental | None |
| [free-11-russian-20250510-rc7.1](free-11-russian-20250510-rc7.1.md) | 11 | Experimental | None |
| [free-09-chinese-20221230-nxp-rc45](free-09-chinese-20221230-nxp-rc45.md) | 9 | Supported | None |
| [passion-11-russian-20260403-2.1.4.80](passion-11-russian-20260403-2.1.4.80.md) | 11 | Supported | Experimental |

Each profile has primary and secondary multimedia screens of 1920×720. Free on Android 11 also declares a 1902×540 rear display. Passion declares a 1280×720 QNX display for the HUD. See the [screens window](../how/window.md#screens).

For Free Sport+ RC1, RC13.1 and RC7.1, use `--cluster=off` during [preparation](../how/preparation.md#build). The profiles declare QNX inputs, so automatic selection may attempt to prepare an unsupported cluster.

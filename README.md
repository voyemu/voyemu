# Voyemu

English | [Русский](README.ru.md) | [Changelog](CHANGELOG.md)

Voyemu runs the original Android multimedia software of Voyah vehicles and, where the profile supports it, the QNX instrument cluster. Firmware is not included. Preparing a machine requires OEM inputs from the vehicle or an over-the-air (OTA) update archive.

Voyemu emulates steering-wheel button presses and vehicle parameter input. Through the Voyemu API, scripts take screenshots, read the UI element tree, send input and observe CAN messages.

A firmware profile describes the original inputs and their adaptations; a prepared machine contains the guest images, resources and writable disks.

Voyemu runs on macOS 15+ with Apple Silicon, on Windows x64 and on Linux x64 with glibc 2.34+, a CA bundle and OpenSSL 3. The table below gives the status of each profile.

[Install](#install) · [Quick start](#quick-start) · [Documentation](#documentation)

## Profiles

| Profile | Firmware | Country | Android | Multimedia | Cluster |
| --- | --- | --- | --- | --- | --- |
| `free-09-chinese-20221230-nxp-rc45` | Free NXP RC45 | China | 9 | supported | none |
| `free-09-chinese-20260106-6.0.3` | Free 6.0.3 | China | 9 | supported | supported |
| `free-11-chinese-20250710-6.11.1` | Free 6.11.1 | China | 11 | supported | supported |
| `free-11-chinese-20260731-7.3.1` | Free 7.3.1 | China | 11 | supported | supported |
| `free-11-russian-20250510-rc7.1` | Free Sport+ RC7.1 | Russia | 11 | experimental | not prepared yet |
| `free-11-russian-20251113-rc13.1` | Free Sport+ RC13.1 | Russia | 11 | experimental | not prepared yet |
| `free-11-russian-20260318-rc1` | Free Sport+ RC1 | Russia | 11 | experimental | not prepared yet |
| `passion-11-russian-20260403-2.1.4.80` | Passion 2.1.4.80 | Russia | 11 | supported | experimental |

`./voyemu list` shows the installed profiles. Check the [profile page](https://github.com/voyemu/voyemu/blob/main/docs/profiles/index.md) for the required OEM inputs and Android guest architecture. It must match the host processor architecture.

## Install

[Voyemu 1.0.0-beta7](https://github.com/voyemu/voyemu/releases/tag/v1.0.0-beta7) is a prerelease with archives for macOS arm64 and Linux x64 (`.tar.xz`) and Windows x64 (`.zip`).

Compare the archive's SHA-256 with `SHA256SUMS` from the same release. Extract the entire archive to a writable location and enter the directory containing the launcher and `profiles/`. In PowerShell, use `.\voyemu.exe` instead of `./voyemu`.

Alternatively, on macOS and Linux, install with [Homebrew](https://github.com/voyemu/voyemu/blob/main/docs/dev/release.md#homebrew): `brew install voyemu/tap/voyemu`, then `cd "$(brew --prefix)/var/voyemu"`.

## Quick start

Check `./voyemu --version` and `./voyemu help` first. The example below applies when `build` accepts `--source`. For beta7, follow the [beta7 quick start](https://github.com/voyemu/voyemu/blob/v1.0.0-beta7/README.md#quick-start) instead.

Replace `path/to/update.zip` with the path to the `update.zip` archive for the Chinese Free 6.11.1 firmware. On x64 hosts, this example requires hardware virtualization and access to the host GPU.

`deps` downloads and installs the tools. `build` imports the firmware, prepares a new machine and checks that the guests boot. Once preparation succeeds, `start` opens the window.

```sh
./voyemu deps free-11-chinese-20250710-6.11.1
./voyemu build free-11-chinese-20250710-6.11.1 machines/free-demo --source="path/to/update.zip"
./voyemu start machines/free-demo
```

To run the stopped machine again, repeat only the last command. `start` takes the path to the directory containing `runtime.json`, not a profile ID. `./voyemu status machines/free-demo` shows the session status and `./voyemu stop machines/free-demo` stops it.

## Documentation

- [Launch and sessions](https://github.com/voyemu/voyemu/blob/main/docs/how/launch.md): lifecycle commands, subsystems, launch options and QNX frames over gRPC.
- [Preparation](https://github.com/voyemu/voyemu/blob/main/docs/how/preparation.md): `deps`, `build --source` and `export`, with the input route of each [profile](https://github.com/voyemu/voyemu/blob/main/docs/profiles/index.md).
- [Profiles and machines](https://github.com/voyemu/voyemu/blob/main/docs/how/profiles-machines.md) and [local roots](https://github.com/voyemu/voyemu/blob/main/docs/how/local-roots.md): where everything is stored, persistent guest data and copying a machine.
- [Voyemu API](https://github.com/voyemu/voyemu/blob/main/docs/how/api.md): requests, ownership, receipts and the reference of every operation.
- [Build](https://github.com/voyemu/voyemu/blob/main/docs/dev/build.md), [tests](https://github.com/voyemu/voyemu/blob/main/docs/dev/tests.md) and [CI](https://github.com/voyemu/voyemu/blob/main/docs/dev/ci.md): building and checking Voyemu from source.
- [All documentation](https://github.com/voyemu/voyemu/blob/main/docs/index.md).

Voyemu code is covered by [MIT](LICENSE). Third-party code and tools retain their own licenses; see [third-party notices](https://github.com/voyemu/voyemu/blob/main/src/licenses/README.md).

OEM firmware files and derived vehicle images are excluded from public source code. Recipes with a `guard` and checked binary offsets describe adaptations; OEM artwork is extracted into the prepared machine. The project license does not grant permission to redistribute OEM materials. Voyemu is not affiliated with the vehicle manufacturer.

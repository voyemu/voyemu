# Local roots

The installation keeps local state in four directories under `.local/`, separate from prepared machines. For the rationale, see [the `.local` roots](../why/local-roots.md).

| Root | Content | Retention |
| --- | --- | --- |
| `.local/profiles/` | OEM inputs per profile and shared immutable inputs | Keep originals, kits and receipts; another import may be impossible |
| `.local/toolchains/` | Downloads, installed tools, the Android SDK, the QNX engine and `installed.json` | Check that pinned assets are available before relying on `deps` to restore tools |
| `.local/work/` | Build trees, temporary jobs and automation receipts | Keep signing keys, patches, logs and receipts. Reclaim only reproducible outputs with no consumers |
| `.local/machines/<name>/` | Session state of one machine | Preserve logs and the checkpoint. Without the checkpoint Android cold-boots |
| `.local/machines/.snapshots/<name>/` | Saved disk snapshots of one machine | Snapshot data cannot be rebuilt from the current machine disks |

## .local/profiles

When importing an archive or reading a vehicle, `build` and `export` stage verified inputs and receipts in `.local/profiles/<profile>/`. On exit the command tries to remove only its own temporary imports. Retained imports do not replace an explicit `--source`. `build --source=DIR` reads an [exported kit](preparation.md#export) in place. `build` stores verified companion files in `.local/profiles/<profile>/sdk-companion/<key>/`. The key identifies the resolved recipe and its output pins. Inputs shared by several profiles, such as the base Android system images, live in `.local/profiles/common/`. Published inputs stay immutable.

A profile with `android.system_base` keeps the image of the vehicle system partition in `.local/profiles/<profile>/system-base/`: `system.img`, its manifest `manifest.tsv` and `receipt.json` with the SHA-256 and size of the image and the manifest pin of the profile. `build` uses the image only while the receipt matches the pin of the profile and the size of the image; otherwise `build` stops instead of using an unverified base.

## .local/toolchains

`deps` shares tools directly under `.local/toolchains/`. An archive is `archive-<sha256>.<format>`; Java libraries and the public platform use `jar-<sha256>.jar` with the SHA-256 of the JAR itself. Keep the original internal layout only for the SDK and NDK, JDK, Java runtime, CMake, Zig, clang-tidy and dependency sources that require it. Only the source inputs that the pinned Java helper must read from `downloads/sources/` stay there, without a second copy.

`installed.json` binds QEMU and ANGLE to this host. A binding is reused only after checking the selected engine and the current host paths. A successful `deps --offline` command alone does not establish preparation readiness: check `preparation_tools_ready` in its result.

## .local/work

Builds of Voyemu itself, preparation stages and temporary files go to `.local/work/`. Choose a private [build directory](../dev/build.md) for each concurrent build. Automation keeps registered operations and their receipts in `.local/work/automation/`, so `operation.get` works only while they exist. [Command logs](logs.md#command-log) go to `.local/work/logs/` and rotate when a command starts.

A successful `build` releases the outputs of its own preparation once the machine is published: the candidate Android disks, the artifacts it prepared and the QNX images it built and accepted. Receipts, logs, frames, signing keys and source patches of that preparation stay, as do shared inputs, outputs of a failed preparation and QNX inputs passed with `--reuse-qnx`. A file that no longer matches its receipt and a directory another preparation reads stay too; `build_outputs.retained` in the internal build result lists their paths and reasons. The error log records retention without the paths.

For a profile that supports `--reuse-qnx`, a retained acceptance can move between installations that use the same path format, such as macOS and Linux. To do this, copy the original `acceptance.json`, `source-receipt.json` and `cold-boot-evidence.json` into one directory under the receiving installation's `.local/work/`. Pass the receipt and its original SHA-256 with `--reuse-qnx` and `--reuse-qnx-sha256`. Pass the directory holding the matching `qnx/` images with `--reuse-qnx-source`. Voyemu verifies each proof and image against its recorded SHA-256. The cold-boot evidence refers to the source host. Verify the run of the cluster separately on the receiving host.

## .local/machines

The leading dot keeps `.snapshots` separate from a machine named `snapshots`. Voyemu does not move snapshots from the former `.local/snapshots/<name>/` directory automatically. Stop the machine and move only verified complete `NAME.snapshot` directories into `.local/machines/.snapshots/<name>/`, never replacing existing data. Do not move the runtime directory.

`.local/machines/<name>/` belongs to the machine directory with the same name. It holds the active session marker, one directory per session under `sessions/<id>/` with its logs and frame state, and the Android checkpoint. Machine disks with installed data are not here: they stay in `machines/<name>/`, see [profiles and machines](profiles-machines.md).

`voyemu machine snapshot MACHINE_PATH --name NAME` saves the writable Android and QNX disks of a stopped machine in `.local/machines/.snapshots/<name>/NAME.snapshot/`, one directory per snapshot with its disks and `manifest.json`, and `voyemu machine restore MACHINE_PATH --name NAME` puts them back; see [launch](launch.md). Restore replaces the current disk contents. First save the current state under another snapshot name. A copy of `machines/<name>/` does not include snapshots. Preserve both the machine and its snapshots.

Do not delete entire roots. Before reclaiming space, check for active sessions, builds, automation, locks and backing disk references. Keep unique data and any outputs still needed.

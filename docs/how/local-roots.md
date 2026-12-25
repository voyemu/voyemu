# Local roots

Everything Voyemu keeps locally, apart from machines, lives in five roots under `.local/` in the installation root. Each root has one kind of data and one deletion rule; the reasons are in [five `.local` roots](../why/local-roots.md).

| Root | Content | Deleting it |
| --- | --- | --- |
| `.local/profiles/` | OEM inputs per profile and shared immutable inputs | Requires importing the OEM inputs again with `build --source` or `export` |
| `.local/toolchains/` | Downloads, installed tools, the Android SDK, the QNX engine and `installed.json` | Restore with `deps` |
| `.local/build/` | Build trees, temporary jobs and automation receipts | Safe when no build, preparation, session or automation uses it; outputs are rebuilt and saved receipts are lost |
| `.local/machines/<name>/` | Session state of one machine | Safe when the machine has no session; the next start recreates it and cold-boots Android |
| `.local/snapshots/<name>/` | Saved disk snapshots of one machine | Loses the snapshots for good; safe when no `machine snapshot` or `machine restore` of the machine runs |

## .local/profiles

`build --source` and `export` publish the verified inputs of a profile into `.local/profiles/<profile>/` for the command, together with the import receipts, and remove their own imports when it ends; a kit selected with `--source=DIR` is read in place. Retained inputs of earlier imports stay. `build` stores verified companion files in `.local/profiles/<profile>/sdk-companion/<key>/`. The key identifies the resolved recipe and its output pins. Inputs shared by several profiles, such as the base Android system images, live in `.local/profiles/common/`. Published inputs stay immutable.

A profile with `android.system_base` keeps the image of the vehicle system partition in `.local/profiles/<profile>/system-base/`: `system.img`, its manifest `manifest.tsv` and `receipt.json` with the SHA-256 and size of the image and the manifest pin of the profile. `build` uses the image only while the receipt matches the pin of the profile and the size of the image; otherwise `build` stops instead of using an unverified base.

## .local/toolchains

`deps` downloads pinned archives into `.local/toolchains/downloads/` and installs each tool into its own directory, for example `.local/toolchains/native-sdk/` for the Android SDK. There is one canonical copy of each pinned tool, shared by every machine. `installed.json` binds QEMU and ANGLE to this host. When the QNX engine is available, `deps` creates the binding on first installation and leaves existing bindings in place.

## .local/build

Builds of Voyemu itself, preparation stages and temporary files go to `.local/build/`. The default build tree `.local/build/native/` places the launcher in the installation root. Automation keeps registered operations and their receipts in `.local/build/automation/`, so `operation.get` works only while they exist. [Command logs](logs.md#command-log) go to `.local/build/logs/` and rotate when a command starts.

A successful `build` releases the outputs of its own preparation once the machine is published: the candidate Android disks, the artifacts it prepared and the QNX images it built and accepted. Receipts, logs, frames, signing keys and source patches of that preparation stay, as do shared inputs, outputs of a failed preparation and QNX inputs passed with `--reuse-qnx`. A file that no longer matches its receipt and a directory another preparation reads stay too; the `build_outputs` field of the result and an error-level log entry list each kept output.

For a profile that supports `--reuse-qnx`, a retained acceptance can move between installations that use the same path format, such as macOS and Linux. To do this, copy the original `acceptance.json`, `source-receipt.json` and `cold-boot-evidence.json` into one directory under the receiving installation's `.local/build/`. Pass the receipt and its original SHA-256 with `--reuse-qnx` and `--reuse-qnx-sha256`. Pass the directory holding the matching `qnx/` images with `--reuse-qnx-source`. Voyemu verifies each proof and image against its recorded SHA-256. The cold-boot evidence refers to the source host. Verify the run of the cluster separately on the receiving host.

## .local/machines

`.local/machines/<name>/` belongs to the machine directory with the same name. It holds the active session marker, one directory per session under `sessions/<id>/` with its logs and frame state, and the Android checkpoint. Machine disks with installed data are not here: they stay in `machines/<name>/`, see [profiles and machines](profiles-machines.md).

## .local/snapshots

`voyemu machine snapshot MACHINE_PATH --name NAME` saves the writable Android and QNX disks of a stopped machine in `.local/snapshots/<name>/NAME.snapshot/`, one directory per snapshot with its disks and `manifest.json`, and `voyemu machine restore` puts them back; see [launch](launch.md). Snapshots are user data that nothing can rebuild, unlike `.local/build/` and `.local/machines/`, and they stay in the installation: a copy of `machines/<name>/` does not carry them. Delete one snapshot directory, or the directory of a machine, to free space; directories named `.pending-*` are the staging of an unfinished snapshot, and the next snapshot or restore of the machine removes them.

Never delete a root while a session, build, preparation or automation uses it. Stop its consumers first; the supervisor owns the files of an active session.

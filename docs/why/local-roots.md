# The four `.local` roots

## Decision

Local state lives in exactly four roots under `.local/`: `profiles` for OEM inputs and shared immutable preparation inputs, `toolchains` for installed tools and downloads, `build` for reproducible outputs and temporary jobs, and `machines` for per-machine state: the runtime of one machine that Voyemu recreates when absent and the `.snapshots/<name>/` directory of its saved disk snapshots, which nothing can rebuild. Persistent guest disks and installed data stay in `machines/<name>/` outside `.local/`.

## Context

Voyemu handles data with different lifetimes and owners: firmware that the user imports, pinned tools, rebuildable outputs, launch state and guest disks with installed applications. Mixing them makes it unclear what can be deleted, shared or copied.

## Alternatives

**One cache directory for everything.** Deleting the cache to free space could remove OEM inputs or a session's live state.

**Per-tool directories as each tool chooses.** Tools, downloads and outputs scatter across the project and the user's home directory.

## Argument

Each root has one rule. Only remove reproducible outputs from `build` after checking that no job or machine still needs them. `toolchains` holds one canonical copy of each pinned tool, shared by every machine. `profiles` holds inputs that do not change after import. The session state of a machine in `.local/machines/<name>` is recreated when absent, so a machine copy does not carry stale session state; its `.snapshots/<name>/` directory holds user data that nothing rebuilds and does not share the deletion rule of the session state or of `build`. Snapshot data stays outside `machines/<name>/`, so a copy of a machine does not carry every saved set of its disks.

## Consequences

A copy of `machines/<name>/` preserves installed data without `.local/machines/`; Voyemu recreates that state and cold-boots when checkpoints are absent. Separate jobs share immutable inputs and create only writable overlays instead of copying SDK or project trees. See [profiles and machines](profiles-machines.md) for what a machine embeds. [Local roots](../how/local-roots.md) lists what each root holds and when it is safe to delete.

# Private state files

## Decision

Voyemu keeps its private JSON state, such as the vehicle model, session records and receipts, in files that every host reads and writes the same way. Readers and writers of the files of one directory take one exclusive lock of that directory in turn and wait for it at most five seconds; a longer wait fails with `STATE_LOCK_TIMEOUT`. A writer writes a staging file next to the target, flushes it to the device, atomically replaces the target with it and flushes the directory entry. A reader accepts only an ordinary file with one name that belongs to the current user. A directory of state files belongs to the current user as well.

## Context

Several processes of one user share state files: the CLI, the session supervisor and the API. A reader must never see a half-written file, and a writer must never lose a published one. Windows refuses to replace a file that another process holds open, while POSIX replaces it and keeps the open file readable. Under Wine a replacement can also meet a short-lived open of the target by the system.

## Alternatives

**Lock-free readers on POSIX and locked readers on Windows.** This was the earlier design. A test of readers on Linux said nothing about Windows, and the timeouts, owner checks and error details differed between hosts.

**A lock per file.** POSIX cannot lock a name that a replacement gives to a new file without an extra lock file next to each state file. One lock per directory needs no extra file and covers the staging files as well.

**No retry of the replacement.** A Windows indexer or the metadata reads of Wine would then fail a publication that a moment later succeeds.

## Argument

Taking the lock in readers costs a few microseconds on POSIX and makes the reader consistency of every host the one that the tests check on Linux CI. The stricter check of each host now applies everywhere: the owner of files and directories, files with a second name, the flush of the directory and the timeout. On Windows, a transient sharing conflict is retried for at most 250 ms and only while neither the target nor the staging file changed; on POSIX, a failed `rename` is reported without retry.

## Consequences

`src/app/core/model.cpp` holds the one implementation of the store; `src/app/os/state_file_*` and `os::DirectoryLock` hold the host calls. The lock is a `flock` of the directory on POSIX and a named mutex of the canonical directory and the user on Windows; the OS releases it when its holder exits. A state file with a hard link is rejected on every host. Windows also accepts SYSTEM and Administrators as the owner, as its other owner checks do: they own what an elevated member of Administrators creates. Windows sets the private DACL of a directory when it creates it and does not change the DACL of an existing directory, because Wine ignores such a change. See [single implementation](single-implementation.md) and [error codes](error-codes.md).

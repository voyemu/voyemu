# Errors

Every Voyemu failure has an uppercase code and a message, written as `CODE: message`. The code tells the client what failed and whether the operation could have taken effect. The rule behind it is in [error codes and the unknown outcome](../why/error-codes.md).

## Error object

A failed [Voyemu API](api.md) response has `ok: false` and an `error` object:

```json
{"schema":1,"request_id":"tap-1","operation_id":"0123456789abcdef0123456789abcdef","elapsed_ms":0.25,"ok":false,"error":{"code":"TEST_BUSY","message":"another automation writer or capture is active","retryable":true,"outcome":"not_started"}}
```

| Field | Meaning |
| --- | --- |
| `code` | The uppercase code before the colon |
| `message` | The text after the colon, at most 1024 bytes |
| `retryable` | `true` only where repeating the request is safe |
| `outcome` | `not_started` or `unknown` |
| `details` | Optional; input and machine identity failures add structured details |

## Outcome

A code ending in `_UNKNOWN` means the guest may already have acted. If saving the final receipt fails, the API returns `TEST_OPERATION_RECORD` with the same `outcome: unknown`. Instead of repeating the action, the client checks the guest state or requests the receipt with `operation.get`. For `outcome: not_started`, the client addresses the cause of rejection. A new attempt at a registered action needs a new `request_id`.

## Retryable failures

`retryable: true` means a repeat is safe. For example, a client can repeat a read with an unknown outcome, not the action whose effect it was checking:

| Code | Situation |
| --- | --- |
| `TEST_BUSY` | Another automation writer or screenshot is active, or the session watch limit has been reached |
| `IPC_BUSY` | The supervisor reached its limit of active connections or waiting readers and rejected the request before dispatch |
| `CLUSTER_UI_NOT_READY` | The cluster cannot be observed yet |
| `TREE_TIMEOUT`, `TREE_TIMEOUT_UNKNOWN`, `TREE_TRANSPORT_UNKNOWN` | A UI tree read timed out or lost its transport |
| `CAN_TIMEOUT`, `CAN_TIMEOUT_UNKNOWN`, `CAN_TRANSPORT_UNKNOWN` | A CAN read timed out or lost its transport |

## Common codes

| Code | Meaning |
| --- | --- |
| `TEST_SCHEMA` | The parsed request is not an object with integer `schema: 1`; the response has `request_id: null` |
| `TEST_ARGUMENT` | A field is missing, malformed or out of range; also malformed JSON on `stdin` for `voyemu test` |
| `TEST_UNSUPPORTED` | Unknown operation or a capability this machine does not have |
| `TEST_SESSION` | The session ID is invalid, or the session is unknown, ambiguous, stopped or changed |
| `TEST_OWNERSHIP` | The request changes a session without its ownership |
| `REQUEST_CONFLICT` | The `request_id` was already used with different content |
| `PROFILE_NOT_PREPARED` | The selected machine has no prepared launch configuration |
| `MACHINE_OUTDATED` | The machine was prepared by an earlier launcher in a form this one does not read; prepare it again with `build` |
| `FILESYSTEM` | A file operation failed; the message names the operation, the path and the reason given by the system |
| `SYSTEM` | Another system call failed; the message gives its reason |
| `INTERNAL_ERROR` | An unexpected failure without a code; diagnostics may omit the original message |
| `IPC_PROTOCOL` | A supervisor response is malformed JSON or has the wrong shape |

A failure without its own code that happens after the operation sent its action to the supervisor gets the `_UNKNOWN` form of its code: `FILESYSTEM_UNKNOWN`, `SYSTEM_UNKNOWN`, `INTERNAL_ERROR_UNKNOWN` or `IPC_PROTOCOL_UNKNOWN`.

Host code never hides a known failure behind `INTERNAL_ERROR`. Malformed JSON that host code reads for itself gives `JSON` on the command line. Codes of other areas, such as `FETCH_MISSING` for missing OEM inputs or `CLI_COMMAND` for an unknown command, follow the same format.

## Command line

For commands other than `test`, `0` means success. `build` returns `3` if it reports that preparation of the selected subsystems is incomplete. `check` returns `3` if its report shows no Android launch configuration; a missing cluster alone does not change the exit code. Argument errors, exceptions and a rolled-back `machine restore` return `4`.

Exceptions print `Voyemu: CODE: message` on `stderr`. If no translation is available and a [log](logs.md#command-log) is open, the command prints the code and log path instead. Ctrl+C during preparation stops the command at a safe point with `INTERRUPTED` and exit code `130`. See the [Voyemu API](api.md) for `test` exit codes.

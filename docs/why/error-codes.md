# Error codes and the unknown outcome

## Decision

Host code reports a failure as `VoyemuError("CODE", "message")`, whose text is `CODE: message`. The API turns the uppercase `CODE` into `error.code`, and the CLI maps the response to its exit code. When handling an exception, the API sets `outcome: unknown` for codes ending in `_UNKNOWN` and `outcome: not_started` otherwise. Separately, a failure to save the final receipt returns `TEST_OPERATION_RECORD` with `outcome: unknown`. An exception without a code gets `FILESYSTEM` or `SYSTEM` by its kind, on the command line also `JSON`, and any other one `INTERNAL_ERROR`; code must not hide a known failure behind it. The API gives a JSON exception `TEST_ARGUMENT` before the first supervisor exchange and `IPC_PROTOCOL` after it, and appends `_UNKNOWN` to the code of such an exception once the operation has sent its action.

## Context

API clients drive long-running guests: a reboot, a tap or a `flush` can fail after the guest has already acted. A client has to decide whether to repeat a request, and a wrong decision either repeats an action or abandons one that never ran.

## Alternatives

**A separate outcome field chosen at each throw site.** The code and the outcome can disagree, and a reviewer must check both at every site.

**Numeric error codes.** They say nothing at the throw site and need a lookup table in every client.

**Mapping unexpected failures to one generic code.** The client loses the information it needs to decide on a retry.

## Argument

The suffix shows how the API classifies an exception at the throw site. A client checks `error.outcome`, not just the suffix: for `unknown` it checks guest state or reads the receipt with `operation.get` instead of automatically repeating an action.

## Consequences

A failure path that may have reached the guest needs an `_UNKNOWN` code. The `retryable` flag is set separately and only for failures where a retry is safe, such as a busy session or the timeout of a read-only observation. Repeating the same registered action returns its saved receipt instead of executing it again, see the [Voyemu API](../how/api.md). [Errors](../how/errors.md) lists the error fields and common codes.

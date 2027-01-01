#!/bin/bash
# Runs the clang-tidy checks that a CI run needs in a built tree: tidy-check when FULL is true, else
# the checks that src/dev/ci/ChangeScope.java selects for the paths in CHANGES, one per line, by the
# dependencies that Ninja recorded during the build. -k 0 reports every failing check.
# Usage: FULL=true|false CHANGES=<paths> src/dev/ci/tidy.sh BUILD
set -euo pipefail
build=${1:?build directory required}
if [[ "${FULL:?}" == true ]]; then
    targets=(tidy-check)
else
    printf '%s\n' "${CHANGES:-}" > "$build/changes.txt"
    ninja -C "$build" -t deps > "$build/deps.txt"
    selection=$(java src/dev/ci/ChangeScope.java tidy "$build/changes.txt" "$build" "$build/deps.txt")
    # Native Java writes CRLF even when invoked from Git Bash.
    selection=${selection//$'\r'/}
    targets=()
    [[ -z "$selection" ]] || mapfile -t targets <<< "$selection"
fi
if ((${#targets[@]} == 0)); then
    echo "No checked source changed"
    exit 0
fi
echo "clang-tidy targets: ${#targets[@]}"
cmake --build "$build" --parallel 4 --target "${targets[@]}" -- -k 0

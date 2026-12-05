#!/usr/bin/env bash
set -euo pipefail
umask 077
repo=$(cd "$(dirname "$0")/../../../.." && pwd -P)
tests="$(cd "$(dirname "$0")" && pwd -P)"
mkdir -p "$repo/.local/build/jobs"
boundary_test_dir=$(mktemp -d "$repo/.local/build/jobs/can-boundary-host-test.XXXXXXXX")
trap 'rm -rf "$boundary_test_dir"' EXIT
# Every profile simulator and observer must speak the boundary ABI of its development kernel. Each
# recipe names the C sources and headers of the simulator and the C sources and headers of the
# observer; all profiles share them in profiles/common.
for recipe in \
    common/components/can-simulator:common/components/can-simulator:common/components/can-model-observer:common/components/can-model-observer; do
    IFS=: read -r sources headers observer_sources observer <<< "$recipe"
    common="$repo/profiles/$sources/src"
    headers="$repo/profiles/$headers/src"
    observer_sources="$repo/profiles/$observer_sources/src"
    observer="$repo/profiles/$observer/src"
    for test in "$tests"/*.test.c; do
        name=$(basename "$test" .test.c)
        ${CC:-cc} -D_DARWIN_C_SOURCE -D_DEFAULT_SOURCE -std=c11 -Wall -Wextra -Werror -Wno-sign-compare \
            -I"$headers" -I"$observer" -I"$observer_sources" \
            "$test" "$common/boot_id.c" "$common/mcu_model.c" "$common/model_fixture.c" \
            "$common/model_oracle.c" "$common/model_protocol.c" "$common/model_queue.c" \
            "$common/observer_protocol.c" -o "$boundary_test_dir/$name"
        "$boundary_test_dir/$name"
        printf '%s %s PASS\n' "${headers%/components/*}" "$name"
    done
done

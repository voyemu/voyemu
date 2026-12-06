#!/bin/bash
set -euo pipefail
# Exercises the exact pin reader used by the workflows, with CMake as the only tool on its PATH.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
reader="$project/src/dev/ci/workflow-pin.cmake"
cmake=$(command -v cmake)
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/workflow-pin.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p bin src/app
ln -s "$cmake" bin/cmake
if PATH="$work/bin" command -v jq >/dev/null; then
    echo "jq unexpectedly available" >&2
    exit 1
fi
jdk_dir=.local/toolchains/jdk-25.0.5+8
jdk="{\"directory\":\"$jdk_dir\"}"
manifest="{\"developerTools\":{\"linuxBuild\":{\"jdk\":$jdk}}}"
write() {
    printf '{"developerTools":{"linuxBuild":{"jdk":%s}}}\n' "$1" > src/app/toolchain.json
}
read_pin() {
    PATH="$work/bin" cmake "-DPIN=$1" -P "$reader"
}
reject() {
    if read_pin "$1" > actual 2> rejected.log; then
        echo "Accepted invalid $1: $2" >&2
        exit 1
    fi
    test ! -s actual
}
write "$jdk"
read_pin linux-jdk-directory > actual
printf '%s\n' "$jdk_dir" | cmp - actual
reject foreign-pin "unknown operation"

for input in "${manifest%?}" "$manifest true" "${manifest%?},}" "// comment $manifest"; do
    printf '%s\n' "$input" > src/app/toolchain.json
    reject linux-jdk-directory "malformed toolchain JSON"
done
write '{"directory":1}'
reject linux-jdk-directory "non-string directory"
write '{"directory":".local/toolchains/../outside"}'
reject linux-jdk-directory "unsafe directory"
write '{}'
reject linux-jdk-directory "missing directory"

printf 'Workflow pin reader passed with no jq on PATH\n'

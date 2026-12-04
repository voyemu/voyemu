#!/bin/bash
set -euo pipefail
# Run the real CI selector against isolated JSON manifests; nothing is downloaded or built.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
selector="$project/src/dev/ci/qnx-host-select.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/qnx-host-select.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export GITHUB_REPOSITORY GITHUB_REF_TYPE GITHUB_REF_NAME INPUT_HOST REPRODUCIBLE VERIFIED_RUN
export GITHUB_OUTPUT="$work/output"
mkdir bin
ln -s "$(command -v cmake)" bin/cmake
ln -s "$(command -v dirname)" bin/dirname
run() {
    PATH="$work/bin" /bin/bash "$selector"
}
sha=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
tag=qnx-host-macos-arm64-aaaaaaaa
url="https://github.com/voyemu/voyemu-deps/releases/download/$tag/qnx-host-macos-arm64.zip"
# Writes the manifest from the variables that each case changes after reset.
write() {
    mkdir -p src/app
    printf '{"schema":1,"qnxEngines":{"macos_arm64":%s,"linux_x64":%s,"windows_file_backend":%s}}\n' "$mac" "$linux" "$windows" > src/app/toolchain.json
}
reset() {
    GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main GITHUB_REPOSITORY=voyemu/voyemu INPUT_HOST=macos-arm64
    mac="{\"url\":\"$url\",\"sha256\":\"$sha\"}"
    REPRODUCIBLE=false VERIFIED_RUN=
    linux=null
    windows=null
    : > "$GITHUB_OUTPUT"
}
# Accepts a case whose outputs name the expected engine, SHA-256 and tag.
accept() {
    write
    run
    grep -qx "host=$2" "$GITHUB_OUTPUT"
    section=${2//-/_}
    [[ "$2" != windows-x64 ]] || section=windows_file_backend
    grep -qx "section=$section" "$GITHUB_OUTPUT"
    grep -qx "sha=$3" "$GITHUB_OUTPUT"
    grep -qx "tag=$4" "$GITHUB_OUTPUT"
    grep -qx "asset=qnx-host-$2.zip" "$GITHUB_OUTPUT"
    echo "PASS $1"
}
reject() {
    write
    if run > rejected.log 2>&1; then
        echo "FAIL accepted $1" >&2
        exit 1
    fi
    test ! -s "$GITHUB_OUTPUT"
    echo "PASS reject $1"
}
reset
accept manual-pinned macos-arm64 "$sha" "$tag"
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=$tag
VERIFIED_RUN=12345
accept tag macos-arm64 "$sha" "$tag"
grep -qx 'verified_run=12345' "$GITHUB_OUTPUT"
reset
INPUT_HOST=windows-x64
reject pending-without-reproducibility
REPRODUCIBLE=true
accept manual-pending windows-x64 "" qnx-host-windows-x64
grep -qx "runner=windows-2022" "$GITHUB_OUTPUT"
reset
INPUT_HOST=linux-x64 REPRODUCIBLE=true
accept manual-pending-linux linux-x64 "" qnx-host-linux-x64
grep -qx "runner=ubuntu-24.04" "$GITHUB_OUTPUT"
grep -qx "toolchain=zig-linux-x64" "$GITHUB_OUTPUT"
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=qnx-host-linux-x64-aaaaaaaa
linux="{\"url\":\"https://github.com/voyemu/voyemu-deps/releases/download/qnx-host-linux-x64-aaaaaaaa/qnx-host-linux-x64.zip\",\"sha256\":\"$sha\"}"
accept tag-linux linux-x64 "$sha" qnx-host-linux-x64-aaaaaaaa
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=qnx-host-windows-x64-aaaaaaaa
reject tag-pending
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=qnx-host-macos-arm64-00000000
reject tag-pin-mismatch
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=qnx-host-linux-arm64-aaaaaaaa
reject unknown-tag
reset
INPUT_HOST=linux-arm64
reject unknown-host
reset
GITHUB_REPOSITORY=fork/voyemu
accept independent-checkout-repository macos-arm64 "$sha" "$tag"
reset
mac="{\"url\":\"https://example.invalid/qnx-host-macos-arm64.zip\",\"sha256\":\"$sha\"}"
reject foreign-url
reset
mac="{\"url\":\"$url\",\"sha256\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"}"
reject sha-drift
reset
mac="{\"url\":\"$url\",\"sha256\":\"aaaaaaaa\"}"
reject malformed-sha256
reset
mac="{\"url\":\"$url\"}"
reject missing-sha256
reset
mac="{\"sha256\":\"$sha\"}"
reject missing-url
reset
VERIFIED_RUN=123
reject verified-run-on-branch
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=$tag VERIFIED_RUN=abc
reject nonnumeric-run
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=$tag REPRODUCIBLE=true
reject reproducibility-on-tag
reset
mac=false REPRODUCIBLE=true
reject invalid-pin-type
for bad in '[{}]' '{"qnxEngines":{},}' '{"qnxEngines":"invalid"}'; do
    reset
    printf '%s\n' "$bad" > src/app/toolchain.json
    REPRODUCIBLE=true
    if run > rejected.log 2>&1; then
        echo "FAIL accepted invalid manifest: $bad" >&2
        exit 1
    fi
    test ! -s "$GITHUB_OUTPUT"
done
echo 'PASS reject invalid manifests'

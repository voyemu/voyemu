#!/bin/bash
set -euo pipefail
# Run the real CI selector against isolated JSON manifests; nothing is downloaded or built.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
selector="$project/src/dev/ci/e2fs-helpers-select.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/e2fs-helpers-select.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p src/dev
ln -s "$project/src/dev/ci" src/dev/ci
export GITHUB_REPOSITORY=voyemu/voyemu GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main
export GITHUB_OUTPUT="$work/output"
b=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
d=dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd
f=ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff
g=1111111111111111111111111111111111111111111111111111111111111111
h=2222222222222222222222222222222222222222222222222222222222222222
i=3333333333333333333333333333333333333333333333333333333333333333
printf '%s  %s\n' "$b" api30-root-layout-darwin-arm64 "$g" offline-system-darwin-arm64 \
    "$d" api30-root-layout-linux-x64 "$h" offline-system-linux-x64 \
    "$f" api30-root-layout-win32-x64 "$i" offline-system-win32-x64 > expected-sums
set_sha=$(sha256sum < expected-sums)
tag="e2fs-helpers-${set_sha:0:8}"
base="https://github.com/voyemu/voyemu-deps/releases/download/$tag/"
# Writes the manifest from the variables that each case changes after reset.
write() {
    mkdir -p src/app
    cat > src/app/toolchain.json << EOF
{"e2fsprogs":{"version":"1.47.4","helpers":{
"darwin-arm64":{"api30-root-layout":{$darwin_url"sha256":"$darwin_sha"},
"offline-system":{"url":"${base}offline-system-darwin-arm64","sha256":"$g"}},
"linux-x64":{"api30-root-layout":{"url":"$linux_url",$linux_sha},
"offline-system":{"url":"${base}offline-system-linux-x64","sha256":"$h"}},
"win32-x64":{"api30-root-layout":{"url":"${base}api30-root-layout-win32-x64","sha256":"$f"},
"offline-system":{"url":"${base}offline-system-win32-x64","sha256":"$i"}}}}}
EOF
}
reset() {
    GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main GITHUB_REPOSITORY=voyemu/voyemu
    darwin_url="\"url\":\"${base}api30-root-layout-darwin-arm64\","
    darwin_sha=$b
    linux_sha="\"sha256\":\"$d\""
    linux_url="${base}api30-root-layout-linux-x64"
    rm -f sums
    printf 'previous=kept\n' > "$GITHUB_OUTPUT"
}
accept() {
    write
    bash "$selector" sums
    printf 'previous=kept\ntag=%s\n' "$tag" > expected
    cmp expected "$GITHUB_OUTPUT"
    cmp expected-sums sums
    echo "PASS $1"
}
reject() {
    write
    if bash "$selector" sums > rejected.log 2>&1; then
        echo "FAIL accepted $1" >&2
        exit 1
    fi
    printf 'previous=kept\n' | cmp - "$GITHUB_OUTPUT"
    test ! -e sums
    echo "PASS reject $1"
}
reset
accept manual
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=$tag
accept tag
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=e2fs-helpers-00000000
reject tag-pin-mismatch
reset
darwin_sha=$d
reject sha-drift
reset
linux_url=https://example.invalid/api30-root-layout
reject foreign-url
reset
linux_url="https://github.com/fork/voyemu-deps/releases/download/$tag/api30-root-layout-linux-x64"
reject foreign-repository
reset
linux_url="${base}api30-root-layout-win32-x64"
reject wrong-host
reset
linux_url="${base}offline-system-linux-x64"
reject wrong-helper
reset
GITHUB_REPOSITORY=fork/voyemu
accept independent-checkout-repository
reset
darwin_url=
reject missing-url
reset
linux_sha='"size":1'
reject missing-sha256
reset
linux_sha='"sha256":{"value":"'"$d"'"}'
reject non-string-sha256
reset
darwin_url='"url":false,'
reject non-string-url
reset
darwin_sha=bbbbbbbb
reject malformed-sha256
reset
darwin_sha="$b\""
reject malformed-manifest

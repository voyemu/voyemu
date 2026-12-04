#!/bin/bash
set -euo pipefail
# Run the real CI selector against isolated recipe and pin fixtures, without any profile manifests.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
selector="$project/src/dev/ci/kernel-select.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/kernel-select.XXXXXXXX")
[[ "$work" == "$project/.local/build/jobs/kernel-select."* && -d "$work" ]]
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p src/dev src/app profiles/{common-qinggan-09,common-qinggan-11,common-passion}/components/kernel
ln -s "$project/src/dev/ci" src/dev/ci
printf '{"kind":"development-kernel-source","abi":"arm64-v8a"}\n' > profiles/common-qinggan-09/components/kernel/component.json
printf '{"kind":"development-kernel-source","abi":"arm64-v8a"}\n' > profiles/common-qinggan-11/components/kernel/component.json
printf '{"kind":"development-kernel-variant","base":"common-qinggan-11"}\n' > profiles/common-passion/components/kernel/component.json
export GITHUB_REF_TYPE GITHUB_REF_NAME INPUT_KERNEL INPUT_ABI GITHUB_OUTPUT="$work/output"
base=https://github.com/voyemu/voyemu-deps/releases/download/
sha09=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
sha11=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
sha11x86=cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc
shapassion=dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd
shapassionx86=eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee
pin() {
    local provenance='{"kernel_release":"fixture"}'
    printf '{"sha256":"%s","url":"%s","abi":"%s","provenance":%s}' \
        "$1" "$2" "$3" "${4:-$provenance}"
}
write_manifest() {
    printf '{"developerTools":{"kernelBuild":{"releaseBase":"%s"}},"developmentKernels":{' "${1:-$base}"
    printf '"qinggan-09":{"arm64-v8a":%s},"qinggan-11":{"arm64-v8a":%s,"x86_64":%s},' "$q09" "$q11" "$q11x86"
    printf '"passion":{"arm64-v8a":%s,"x86_64":%s}}}\n' "$passion" "$passionx86"
}
reset() {
    GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main INPUT_KERNEL=qinggan-11 INPUT_ABI=
    q09=$(pin "$sha09" "${base}kernel-qinggan-09-aaaaaaaa/Image" arm64-v8a)
    q11=$(pin "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image" arm64-v8a)
    q11x86=$(pin "$sha11x86" "${base}kernel-qinggan-11-x86_64-cccccccc/Image" x86_64)
    passion=$(pin "$shapassion" "${base}kernel-passion-dddddddd/Image" arm64-v8a)
    passionx86=$(pin "$shapassionx86" "${base}kernel-passion-x86_64-eeeeeeee/Image" x86_64)
    printf 'previous=kept\n' > "$GITHUB_OUTPUT"
}
# accept CASE RECIPE ABI SHA RELEASE_NAME
accept() {
    write_manifest > src/app/toolchain.json
    bash "$selector" > stdout
    test ! -s stdout
    printf 'previous=kept\nkernel=%s\nabi=%s\nset=kernel-%s\nsha=%s\ntag=kernel-%s-%.8s\n' "$2" "$3" "$5" "$4" "$5" "$4" > expected
    cmp expected "$GITHUB_OUTPUT"
    echo "PASS $1"
}
reject() {
    if bash "$selector" > stdout 2> rejected.log; then
        echo "FAIL accepted $1" >&2
        exit 1
    fi
    test ! -s stdout
    printf 'previous=kept\n' | cmp - "$GITHUB_OUTPUT"
    echo "PASS reject $1"
}
reset
accept default-arm64 qinggan-11 arm64-v8a "$sha11" qinggan-11
reset
INPUT_KERNEL=qinggan-09
accept manual-09 qinggan-09 arm64-v8a "$sha09" qinggan-09
reset
INPUT_ABI=x86_64
accept manual-x86 qinggan-11 x86_64 "$sha11x86" qinggan-11-x86_64
reset
INPUT_KERNEL=passion
accept variant-arm64 passion arm64-v8a "$shapassion" passion
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-passion-x86_64-eeeeeeee
accept variant-x86-tag passion x86_64 "$shapassionx86" passion-x86_64
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-bbbbbbbb INPUT_ABI=x86_64
accept arm-tag-overrides-input qinggan-11 arm64-v8a "$sha11" qinggan-11
reset
q11x86=null
accept other-abi-is-not-read qinggan-11 arm64-v8a "$sha11" qinggan-11
reset
q11x86=null INPUT_ABI=x86_64
write_manifest > src/app/toolchain.json
reject missing-abi-pin
reset
q11x86=$q11 INPUT_ABI=x86_64
write_manifest > src/app/toolchain.json
reject mismatched-descriptor-abi
reset
q11x86=$(pin "$sha11x86" "${base}kernel-qinggan-11-cccccccc/Image" x86_64) INPUT_ABI=x86_64
write_manifest > src/app/toolchain.json
reject x86-url-without-abi
reset
q11=$(pin "$sha11" "${base}kernel-passion-bbbbbbbb/Image" arm64-v8a)
write_manifest > src/app/toolchain.json
reject url-names-other-recipe
reset
q11=$(pin bbbbbbbb "${base}kernel-qinggan-11-bbbbbbbb/Image" arm64-v8a)
write_manifest > src/app/toolchain.json
reject short-sha
reset
q11=$(pin "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image" arm64-v8a '{}')
write_manifest > src/app/toolchain.json
reject missing-provenance
reset
write_manifest 'https://example.invalid/' > src/app/toolchain.json
reject foreign-release-base
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-x86_64-bbbbbbbb
write_manifest > src/app/toolchain.json
reject tag-pin-mismatch
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-invalid
write_manifest > src/app/toolchain.json
reject malformed-tag
reset
INPUT_ABI=mips
write_manifest > src/app/toolchain.json
reject unknown-abi
reset
printf '{\n' > src/app/toolchain.json
reject malformed-manifest

#!/bin/bash
set -euo pipefail
# Run the real CI selector against isolated JSON manifests; no kernel inputs are fetched.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
selector="$project/src/dev/ci/kernel-select.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/kernel-select.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p src/dev
ln -s "$project/src/dev/ci" src/dev/ci
export GITHUB_REPOSITORY=voyemu/voyemu GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main INPUT_KERNEL=qinggan-11 INPUT_ABI=
export GITHUB_OUTPUT="$work/output"
base=https://github.com/voyemu/voyemu-deps/releases/download/
# Synthetic profiles: the selector reads the platform and the pins, never the names.
p09=synthetic-09
p11a=synthetic-11-first
p11b=synthetic-11-second
nxp=synthetic-09-nxp
passion=synthetic-passion
sha09=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
sha11=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
write_profile() {
    mkdir -p "profiles/$1"
    printf '{"platform":"%s","android":{"development_kernel":{"sha256":"%s","url":"%s","abi":"arm64-v8a"}}}\n' \
        "$2" "$3" "$4" > "profiles/$1/profile.json"
}
# write_target_profile PROFILE PLATFORM SHA URL: a profile without its own kernel whose x86 build
# target pins an x86_64 kernel.
write_target_profile() {
    mkdir -p "profiles/$1"
    printf '{"platform":"%s","android":{},"targets":{"arm":{"guestAbi":"arm64-v8a"},"x86":{"guestAbi":"x86_64","developmentKernel":{"sha256":"%s","url":"%s","abi":"x86_64"}}}}\n' \
        "$2" "$3" "$4" > "profiles/$1/profile.json"
}
# write_both_profile PROFILE PLATFORM SHA URL X86_SHA X86_URL: a profile kernel and an x86 build
# target with its own kernel.
write_both_profile() {
    mkdir -p "profiles/$1"
    printf '{"platform":"%s","android":{"development_kernel":{"sha256":"%s","url":"%s","abi":"arm64-v8a"}},"targets":{"arm":{"guestAbi":"arm64-v8a"},"x86":{"guestAbi":"x86_64","developmentKernel":{"sha256":"%s","url":"%s","abi":"x86_64"}}}}\n' \
        "$2" "$3" "$4" "$5" "$6" > "profiles/$1/profile.json"
}
# A profile of the platform without a development kernel is not selected.
write_plain_profile() {
    mkdir -p "profiles/$1"
    printf '{"platform":"%s","android":{}}\n' "$2" > "profiles/$1/profile.json"
}
reset() {
    GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main INPUT_KERNEL=qinggan-11 INPUT_ABI=
    mkdir -p src/app profiles/common-qinggan-09/components/kernel profiles/common-qinggan-11/components/kernel \
        profiles/common-passion/components/kernel
    printf '{"kind":"development-kernel-source","abi":"arm64-v8a"}\n' > profiles/common-qinggan-09/components/kernel/component.json
    printf '{"kind":"development-kernel-source","abi":"arm64-v8a"}\n' > profiles/common-qinggan-11/components/kernel/component.json
    printf '{"kind":"development-kernel-variant","base":"common-qinggan-11"}\n' > profiles/common-passion/components/kernel/component.json
    printf '{"developerTools":{"kernelBuild":{"releaseBase":"%s"}}}\n' "$base" > src/app/toolchain.json
    write_profile "$p09" qinggan09 "$sha09" "${base}kernel-qinggan-09-aaaaaaaa/Image"
    write_profile "$p11a" qinggan11 "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image"
    write_profile "$p11b" qinggan11 "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image"
    write_plain_profile "$nxp" qinggan09
    write_plain_profile "$passion" passion
    printf 'previous=kept\n' > "$GITHUB_OUTPUT"
}
# accept KERNEL SHA CASE [ABI]: the ABI of the base recipe has no ABI in its release name.
accept() {
    local abi=${4:-arm64-v8a} name=$1
    [[ "$abi" == arm64-v8a ]] || name=$1-$abi
    bash "$selector" > stdout
    test ! -s stdout
    printf 'previous=kept\nkernel=%s\nabi=%s\nset=kernel-%s\nsha=%s\ntag=kernel-%s-%.8s\n' "$1" "$abi" "$name" "$2" "$name" "$2" > expected
    cmp expected "$GITHUB_OUTPUT"
    echo "PASS $3"
}
reject() {
    local status
    if bash "$selector" > stdout 2> rejected.log; then
        echo "FAIL accepted $1" >&2
        exit 1
    else
        status=$?
    fi
    if [[ "$status" != "${2:-1}" ]]; then
        printf 'FAIL %s exited %s, expected %s\n' "$1" "$status" "${2:-1}" >&2
        exit 1
    fi
    test ! -s stdout
    printf 'previous=kept\n' | cmp - "$GITHUB_OUTPUT"
    echo "PASS reject $1"
}
reset
accept qinggan-11 "$sha11" manual-11
reset
write_profile "$p11b" qinggan11 bbbbbbbbbaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa "${base}kernel-qinggan-11-bbbbbbbb/Image"
reject second-pin-drift
reset
write_profile "$p11b" qinggan11 "$sha11" 'https://example.invalid/Image'
reject second-url-drift
reset
INPUT_KERNEL=qinggan-09
accept qinggan-09 "$sha09" manual-09
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-bbbbbbbb INPUT_KERNEL=qinggan-09
accept qinggan-11 "$sha11" tag-overrides-input
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-09-aaaaaaaa
accept qinggan-09 "$sha09" tag-09
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-aaaaaaaa
reject tag-pin-mismatch
reset
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-qinggan-11-invalid
reject malformed-tag
reset
INPUT_KERNEL=unknown
reject unknown-kernel
reset
printf '{' > "profiles/$p11b/profile.json"
reject malformed-manifest 5
reset
write_profile "$p11b" qinggan09 "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image"
INPUT_KERNEL=qinggan-09
reject other-platform-pin
reset
write_plain_profile "$p11a" qinggan11
write_plain_profile "$p11b" qinggan11
reject no-platform-kernel
reset
printf '{"platform":"qinggan11","android":{"development_kernel":{"url":"%s","abi":"arm64-v8a"}}}\n' \
    "${base}kernel-qinggan-11-bbbbbbbb/Image" > "profiles/$p11b/profile.json"
reject missing-sha256 4
reset
printf '{"platform":"qinggan11","android":{"development_kernel":{"sha256":"%s","abi":"arm64-v8a"}}}\n' \
    "$sha11" > "profiles/$p11b/profile.json"
reject missing-url 4
reset
printf '{"platform":"qinggan11","android":{"development_kernel":{"sha256":false,"abi":"arm64-v8a"}}}\n' > "profiles/$p11b/profile.json"
reject non-string-sha256 4
reset
printf '{"platform":"qinggan11","android":false}\n' > "profiles/$p11b/profile.json"
reject non-object-android 5
reset
printf '{"platform":"qinggan09","android":false}\n' > "profiles/$nxp/profile.json"
accept qinggan-11 "$sha11" other-platform-android-ignored
reset
printf '{"platform":"qinggan11","android":{"development_kernel":[]}}\n' > "profiles/$p11b/profile.json"
accept qinggan-11 "$sha11" non-object-kernel-ignored
reset
write_profile "$p11a" qinggan11 bbbbbbbb "${base}kernel-qinggan-11-bbbbbbbb/Image"
write_profile "$p11b" qinggan11 bbbbbbbb "${base}kernel-qinggan-11-bbbbbbbb/Image"
reject malformed-sha256
reset
write_profile "$p09" qinggan09 "$sha09" 'https://example.invalid/Image'
INPUT_KERNEL=qinggan-09
reject 09-url-drift
reset
printf '{"developerTools":{"kernelBuild":{"releaseBase":"https://example.invalid/"}}}\n' > src/app/toolchain.json
reject foreign-release-base
reset
printf '{}\n' > src/app/toolchain.json
reject missing-release-base 4
# The Passion variant kernel is selected by its own platform, independently of the qinggan11 pin.
shapassion=cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc
reset
INPUT_KERNEL=passion
reject passion-without-pin
reset
write_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image"
INPUT_KERNEL=passion
accept passion "$shapassion" manual-passion
reset
write_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image"
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-passion-cccccccc
accept passion "$shapassion" tag-passion
reset
write_profile "$passion" passion "$shapassion" "${base}kernel-qinggan-11-cccccccc/Image"
INPUT_KERNEL=passion
reject passion-url-names-other-kernel
# A build target of another ABI pins its own kernel, released with the ABI in its name.
shax86=dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd
reset
write_both_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image" "$shax86" "${base}kernel-passion-x86_64-dddddddd/Image"
INPUT_KERNEL=passion INPUT_ABI=x86_64
accept passion "$shax86" manual-passion-x86_64 x86_64
reset
write_both_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image" "$shax86" "${base}kernel-passion-x86_64-dddddddd/Image"
INPUT_KERNEL=passion
accept passion "$shapassion" target-kernel-keeps-arm64-pin
reset
write_both_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image" "$shax86" "${base}kernel-passion-x86_64-dddddddd/Image"
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-passion-x86_64-dddddddd
accept passion "$shax86" tag-passion-x86_64 x86_64
reset
write_both_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image" "$shax86" "${base}kernel-passion-dddddddd/Image"
INPUT_KERNEL=passion INPUT_ABI=x86_64
reject x86_64-url-without-abi
reset
write_target_profile "$passion" passion "$shax86" "${base}kernel-passion-x86_64-dddddddd/Image"
INPUT_KERNEL=passion INPUT_ABI=x86_64
accept passion "$shax86" target-kernel-only x86_64
reset
write_profile "$passion" passion "$shapassion" "${base}kernel-passion-cccccccc/Image"
GITHUB_REF_TYPE=tag GITHUB_REF_NAME=kernel-passion-x86_64-cccccccc
reject x86_64-tag-without-pin
# Two profiles of the platform share the qinggan-11 x86_64 image through their build targets.
reset
write_target_profile "$p11a" qinggan11 "$shax86" "${base}kernel-qinggan-11-x86_64-dddddddd/Image"
write_both_profile "$p11b" qinggan11 "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image" "$shax86" "${base}kernel-qinggan-11-x86_64-dddddddd/Image"
INPUT_ABI=x86_64
accept qinggan-11 "$shax86" shared-target-kernel x86_64
reset
write_target_profile "$p11a" qinggan11 "$shax86" "${base}kernel-qinggan-11-x86_64-dddddddd/Image"
write_both_profile "$p11b" qinggan11 "$sha11" "${base}kernel-qinggan-11-bbbbbbbb/Image" eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee "${base}kernel-qinggan-11-x86_64-eeeeeeee/Image"
INPUT_ABI=x86_64
reject target-pin-drift
reset
INPUT_ABI=mips
reject unknown-abi
# The Android 9 generation selects its x86_64 image the same way, once a build target pins it.
reset
INPUT_KERNEL=qinggan-09 INPUT_ABI=x86_64
reject 09-x86_64-without-pin
reset
write_both_profile "$p09" qinggan09 "$sha09" "${base}kernel-qinggan-09-aaaaaaaa/Image" "$shax86" "${base}kernel-qinggan-09-x86_64-dddddddd/Image"
INPUT_KERNEL=qinggan-09 INPUT_ABI=x86_64
accept qinggan-09 "$shax86" manual-09-x86_64 x86_64
reset
write_both_profile "$p09" qinggan09 "$sha09" "${base}kernel-qinggan-09-aaaaaaaa/Image" "$shax86" "${base}kernel-qinggan-09-x86_64-dddddddd/Image"
INPUT_KERNEL=qinggan-09
accept qinggan-09 "$sha09" 09-target-kernel-keeps-arm64-pin
reset
write_both_profile "$p09" qinggan09 "$sha09" "${base}kernel-qinggan-09-aaaaaaaa/Image" "$shax86" "${base}kernel-qinggan-09-dddddddd/Image"
INPUT_KERNEL=qinggan-09 INPUT_ABI=x86_64
reject 09-x86_64-url-without-abi

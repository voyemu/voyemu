#!/bin/bash
# Run from the checkout root before installing or building kernel inputs.
set -euo pipefail
if [[ "$GITHUB_REF_TYPE" == tag ]]; then
    [[ "$GITHUB_REF_NAME" =~ ^kernel-(qinggan-(09|11)|passion)(-(x86_64))?-([0-9a-f]{8})$ ]] || { echo "Unexpected tag $GITHUB_REF_NAME" >&2; exit 1; }
    kernel=${BASH_REMATCH[1]}
    abi=${BASH_REMATCH[4]}
else
    kernel=$INPUT_KERNEL
    abi=${INPUT_ABI:-}
fi
case "$kernel" in
    qinggan-09|qinggan-11|passion) ;;
    *) echo "Unknown kernel $kernel" >&2; exit 1 ;;
esac
kernel_pin() {
    cmake "-DDEFINITION=$1" "-DQUERY=$2" "-DKERNEL=$kernel" "-DABI=$abi" \
        "-DRELEASE_ABI=${release_abi:-}" -P src/dev/ci/kernel-pin.cmake
}
# Images of the ABI of the base recipe are released as kernel-NAME, images of another ABI as
# kernel-NAME-ABI. A variant recipe builds for the ABIs of its base recipe.
recipe="profiles/common-$kernel/components/kernel/component.json"
kind=$(kernel_pin "$recipe" kind)
if [[ "$kind" == development-kernel-variant ]]; then
    recipe="profiles/$(kernel_pin "$recipe" base)/components/kernel/component.json"
fi
release_abi=$(kernel_pin "$recipe" abi)
abi=${abi:-$release_abi}
[[ "$abi" =~ ^(arm64-v8a|x86_64)$ ]] || { echo "Unknown ABI $abi" >&2; exit 1; }
name=$kernel
if [[ "$abi" != "$release_abi" ]]; then
    name=$kernel-$abi
fi
sha=$(kernel_pin src/app/toolchain.json pin)
tag="kernel-$name-${sha:0:8}"
if [[ "$GITHUB_REF_TYPE" == tag && "$GITHUB_REF_NAME" != "$tag" ]]; then
    echo "Tag $GITHUB_REF_NAME differs from the toolchain pin $tag" >&2
    exit 1
fi
{
    echo "kernel=$kernel"
    echo "abi=$abi"
    echo "set=kernel-$name"
    echo "sha=$sha"
    echo "tag=$tag"
} >> "$GITHUB_OUTPUT"

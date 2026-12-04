#!/bin/bash
# Selects the QNX engine of the qnx-host workflow and checks its pin qnxEngines.<section> in
# src/app/toolchain.json.
# A resource tag must match the published pin. A branch run needs explicit reproducibility
# mode to build when a pin is pending. Run from the checkout root.
set -euo pipefail
if [[ "$GITHUB_REF_TYPE" == tag ]]; then
    [[ "$GITHUB_REF_NAME" =~ ^qnx-host-(macos-arm64|linux-x64|windows-x64)-[0-9a-f]{8}$ ]] || { echo "Unexpected tag $GITHUB_REF_NAME" >&2; exit 1; }
    host=${BASH_REMATCH[1]}
else
    host=${INPUT_HOST:-}
fi
case "$host" in
    macos-arm64) section=macos_arm64 runner=macos-15 set=macos fixtures=false toolchain=zig-macos-arm64 test=qnx_host_test ;;
    linux-x64) section=linux_x64 runner=ubuntu-24.04 set=linux fixtures=false toolchain=zig-linux-x64 test=qnx_host_test ;;
    windows-x64) section=windows_file_backend runner=windows-2022 set=windows fixtures=false toolchain=zig-windows-x64 test=qnx_host_windows_test ;;
    *) echo "Unknown QNX engine host $host" >&2; exit 1 ;;
esac
asset="qnx-host-$host.zip"
reader="$(dirname "$0")/qnx-host-json.cmake"
pin=$(cmake -DMODE=prebuilt "-DCOMPONENT=$section" -P "$reader")
if [[ "$pin" == null ]]; then
    [[ "$GITHUB_REF_TYPE" != tag ]] || { echo "The $section engine pin is pending; pin the asset of a manual run first" >&2; exit 1; }
    [[ "${REPRODUCIBLE:-false}" == true ]] || { echo "A pending engine pin requires reproducible=true" >&2; exit 1; }
    sha=
    tag="qnx-host-$host"
else
    IFS=$'\t' read -r sha url <<< "$pin"
    tag="qnx-host-$host-${sha:0:8}"
    expected="https://github.com/voyemu/voyemu-deps/releases/download/$tag/$asset"
    [[ "$url" == "$expected" ]] || { echo "The $section engine URL $url does not name $expected" >&2; exit 1; }
    if [[ "$GITHUB_REF_TYPE" == tag && "$GITHUB_REF_NAME" != "$tag" ]]; then
        echo "Tag $GITHUB_REF_NAME differs from the $section engine pin $tag" >&2
        exit 1
    fi
fi
reproducible=${REPRODUCIBLE:-false}
verified_run=${VERIFIED_RUN:-}
[[ "$reproducible" == true || "$reproducible" == false ]]
if [[ "$GITHUB_REF_TYPE" == tag ]]; then
    [[ "$reproducible" == false ]] || { echo "Check reproducibility on a branch before dispatching the resource tag" >&2; exit 1; }
    [[ -z "$verified_run" || "$verified_run" =~ ^[0-9]+$ ]] || { echo "Expected a numeric verified_run" >&2; exit 1; }
else
    [[ -z "$verified_run" ]] || { echo "verified_run requires a resource tag" >&2; exit 1; }
fi
{
    echo "reproducible=$reproducible"
    echo "verified_run=$verified_run"
    echo "host=$host"
    echo "section=$section"
    echo "runner=$runner"
    echo "set=$set"
    echo "fixtures=$fixtures"
    echo "toolchain=$toolchain"
    echo "test=$test"
    echo "asset=$asset"
    echo "sha=$sha"
    echo "tag=$tag"
} >> "$GITHUB_OUTPUT"

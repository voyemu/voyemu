#!/usr/bin/env bash
set -euo pipefail
ci=$(cd "$(dirname "$0")" && pwd -P)
kind=$1
work=.local/work/$kind
if [[ $2 == restore ]]; then
    if [[ $3 == true ]]; then
        [[ -s $work/asset/SHA256SUMS ]] || { echo "Missing cached SHA256SUMS" >&2; exit 1; }
        echo route=cached
    else
        echo route=build
    fi
    exit 0
fi

cd "$work"
case $2 in
    cached) mv asset/SHA256SUMS restored.sha256 ;;
    build)
        if [[ $kind == kernel-* ]]; then
            diff -r asset repeat
            mv asset/SHA256SUMS restored.sha256
        else
            cmp "asset/$kind.zip" "repeat/$kind.zip" || { echo "The two builds differ" >&2; exit 1; }
        fi ;;
    *) exit 1 ;;
esac
cd asset
if [[ $kind == qnx-host-* ]]; then
    sha256sum -c "$kind-sources.tar.sha256"
fi
if [[ $kind == qnx-host-windows-x64 ]]; then
    engine=qemu-system-aarch64.exe
    expected=$(cd "$ci/../../.." && cmake -DMODE=windows-engine -P "$ci/qnx-host-json.cmake")
    IFS=$'\t' read -r sha bytes <<< "$expected"
    [[ $(unzip -p "$kind.zip" "$engine" | sha256sum | cut -d' ' -f1) == "$sha" ]] || {
        echo "Windows QNX engine differs from the pinned SHA-256" >&2
        exit 1
    }
    [[ $(unzip -p "$kind.zip" "$engine" | wc -c) -eq "$bytes" ]] || {
        echo "Windows QNX engine differs from the pinned byte extent" >&2
        exit 1
    }
fi
bash "$ci/asset-sums.sh" "$kind" .
if [[ $2 == cached || $kind == kernel-* ]]; then
    cmp SHA256SUMS ../restored.sha256
fi

#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/../scratch.sh"
script=$(cd "$(dirname "$0")" && pwd -P)/matrix-asset.sh
work=$(mktemp -d "$scratch/matrix-asset.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
cd "$work"
name=qnx-host-macos-arm64
run() {
    (cd "$work" && bash "$script" "$name" "$@")
}

fixture() {
    mkdir -p "$work/.local/work/$name"
    cd "$work/.local/work/$name"
    mkdir asset repeat
}

fixture
echo engine > engine
zip -q "asset/$name.zip" engine
echo '{}' > asset/build.json
echo sources > "asset/$name-sources.tar"
(cd asset && sha256sum "$name-sources.tar" > "$name-sources.tar.sha256")

reject() {
    if run "$1" "${3:-}"; then
        echo "Unexpected success: $2" >&2
        exit 1
    fi
}

# One miss commits both runners to a build, even if a cache entry appears later.
[[ $(run restore '') == route=build ]]
route=$(run restore false)
[[ $route == route=build ]]
reject restore 'hit without files' true
reject "${route#route=}" 'missing repeat'
cp "asset/$name.zip" repeat/
run "${route#route=}"
[[ -s asset/SHA256SUMS ]]
[[ $(run restore true) == route=cached ]]
echo different > "repeat/$name.zip"
reject "${route#route=}" 'different repeat despite a later hit'

# A hit hands off the restored files. Eviction before either runner or Compare cannot change them.
mv asset cache
cp -R cache asset
route=$(run restore true)
[[ $route == route=cached ]]
rm -r cache repeat
[[ $(run restore false) == route=build ]]
run "${route#route=}"
echo changed >> asset/build.json
reject cached 'changed cached result'
rm "asset/$name.zip"
reject cached 'missing cached result'

# Equal ZIPs still have to match the Windows runtime pin.
name=qnx-host-windows-x64
fixture
echo '{}' > asset/build.json
echo engine > qemu-system-aarch64.exe
zip -q "asset/$name.zip" qemu-system-aarch64.exe
cp "asset/$name.zip" repeat/
echo sources > "asset/$name-sources.tar"
(cd asset && sha256sum "$name-sources.tar" > "$name-sources.tar.sha256")
reject build 'unpinned Windows executable' 2> error
grep -q 'Windows QNX engine differs from the pinned SHA-256' error

# Kernels compare the complete directories, including the descriptor and build record.
name=kernel-passion
fixture
echo kernel > asset/Image
echo '{}' > asset/build.json
echo '{}' > asset/development-kernel.json
bash "$(dirname "$script")/asset-sums.sh" "$name" asset
cp asset/* repeat/
run build
run cached
echo different > repeat/development-kernel.json
reject build 'different kernel descriptor'
rm -r repeat
reject build 'missing kernel repeat'

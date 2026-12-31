#!/bin/bash
# Wine is fixed to Ubuntu 24.04's maintained LTS package, rather than a floating WineHQ release.
# developerTools.linuxBuild.wine in src/app/toolchain.json pins each package by URL and SHA-256; the
# values are published at https://packages.ubuntu.com/noble/<arch>/<package>/download.
# Runtime dependencies come from the Ubuntu runner's signed APT repositories.
set -euo pipefail
cd "$(dirname "$0")/../../.."
[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || exit 1
pins=$(cmake -P src/dev/ci/wine-pins.cmake)
packages=()
names=()
{
    IFS= read -r version
    IFS= read -r directory
    downloads="$PWD/$directory"
    [[ ! -L .local && ! -L $downloads ]]
    while IFS=$'\t' read -r name url sha; do
        file="$downloads/archive-$sha.deb"
        # The shared pinned download retries transient failures and checks the SHA-256.
        cmake "-DURL=$url" "-DSHA256=$sha" "-DFILE=$file" -P src/dev/toolchains/pinned-download.cmake
        packages+=("$file")
        names+=("$name")
    done
} <<< "$pins"
sudo apt-get update
sudo apt-get install -y --no-install-recommends "${packages[@]}"
for package in "${names[@]}"; do
    [[ $(dpkg-query --show --showformat='${Version}' "$package") == "$version" ]] || exit 1
done
wine --version

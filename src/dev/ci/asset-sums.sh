#!/usr/bin/env bash
# List exactly the pinned output names and the recipe's extra files, never the manifest itself.
set -euo pipefail
export LC_ALL=C
root=$(CDPATH= cd -P -- "$(dirname -- "$0")/../../.." && pwd -P)
expected=$(jq -er --arg kind "$1" --slurpfile tools "$root/src/app/toolchain.json" '
    .kinds[$kind] | [(.pins[] as $path | $tools[0] | getpath($path) | .. | objects |
        .url? // empty | split("/") | last), .extra[]?] | sort[]
' "$root/src/dev/ci/assets.json")

CDPATH= cd -- "$2"
shopt -s nullglob dotglob
files=()
for file in *; do
    [[ $file == SHA256SUMS ]] && continue
    [[ -f $file && ! -L $file && $file != *$'\n'* ]] || exit 1
    files+=("$file")
done
if [[ $(printf '%s\n' "${files[@]}") != "$expected" ]]; then
    echo "Incomplete or unexpected files for $1 in $PWD" >&2
    exit 1
fi
for file in "${files[@]}"; do
    if [[ $file == *.zip ]]; then unzip -tq "$file"; fi
done
rm -f SHA256SUMS
sha256sum -- "${files[@]}" > SHA256SUMS
sha256sum -c SHA256SUMS

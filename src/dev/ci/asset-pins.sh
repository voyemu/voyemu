#!/bin/bash
# Compares or sets the pins of a built asset kind in src/app/toolchain.json.
# Usage: asset-pins.sh check KIND DIR
#        asset-pins.sh write KIND DIR TAG
# DIR holds the built files and their SHA256SUMS. Every {url, sha256} pin below the "pins" sections
# of KIND in src/dev/ci/assets.json names a built file by the last part of its URL, and every built
# file except SHA256SUMS and the "extra" files of KIND has a pin; a new output needs a pin that names
# its file before CI sets it. check exits 0 when every pin has the SHA-256 of its file and 1 when one
# differs; write points every pin at its file in the release TAG of voyemu/voyemu-deps with the
# SHA-256 of the build. Run from the checkout root.
set -euo pipefail
mode=${1:?check or write required}
kind=${2:?asset kind required}
dir=${3:?build directory required}
tag=${4:-}
manifest=src/app/toolchain.json
[[ "$mode" == check || ( "$mode" == write && -n "$tag" ) ]] || { echo "Usage: asset-pins.sh check|write KIND DIR [TAG]" >&2; exit 2; }
definition=$(jq -c --arg kind "$kind" '.kinds[$kind] // error("Unknown asset kind \($kind)")' src/dev/ci/assets.json)
sums=$(cd "$dir" && sha256sum -c --quiet SHA256SUMS > /dev/null &&
    jq -R -n -c '[inputs | capture("^(?<sha>[0-9a-f]{64}) [ *](?<file>.+)$") | select(.file != "SHA256SUMS")
        | {(.file): .sha}] | add // {}' < SHA256SUMS)
base="https://github.com/voyemu/voyemu-deps/releases/download/$tag/"
# The path of every pin below the sections, a section itself included.
paths='[$definition.pins[] as $section | getpath($section) | paths(type == "object" and has("url")) as $p | $section + $p]
    + [$definition.pins[] as $section | select(getpath($section) | type == "object" and has("url")) | $section]'
problems=$(jq -r --argjson definition "$definition" --argjson sums "$sums" "
    . as \$root | ($paths) as \$pins
    | [\$pins[] as \$p | \$root | getpath(\$p + [\"url\"]) | split(\"/\") | last] as \$files
    | (\$pins[] | . as \$p | (\$root | getpath(\$p + [\"url\"]) | split(\"/\") | last) as \$file
        | select(\$sums[\$file] == null) | \"pin \(map(tostring) | join(\".\")) names \(\$file), which the build did not produce\"),
      (\$sums | keys[] | select(. as \$file | (\$files | index(\$file)) == null and (\$definition.extra // [] | index(\$file)) == null)
        | \"built file \(.) has no pin; add a pin that names it\")
    " "$manifest")
[[ -z "$problems" ]] || { echo "$problems" >&2; exit 2; }
if [[ "$mode" == check ]]; then
    differing=$(jq -r --argjson definition "$definition" --argjson sums "$sums" "
        . as \$root | ($paths)[] as \$p | \$root | getpath(\$p) as \$pin | (\$pin.url | split(\"/\") | last) as \$file
        | select(\$pin.sha256 != \$sums[\$file]) | \$file" "$manifest")
    [[ -z "$differing" ]] || { echo "$kind differs from its pins: $(echo $differing)"; exit 1; }
    echo "$kind matches its pins"
    exit 0
fi
jq --indent 4 --argjson definition "$definition" --argjson sums "$sums" --arg base "$base" "
    reduce ($paths)[] as \$p (.; (getpath(\$p + [\"url\"]) | split(\"/\") | last) as \$file
        | setpath(\$p + [\"url\"]; \$base + \$file) | setpath(\$p + [\"sha256\"]; \$sums[\$file]))
    " "$manifest" > "$manifest.new"
mv "$manifest.new" "$manifest"
echo "Pinned $kind to $tag"

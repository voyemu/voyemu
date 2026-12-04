#!/bin/bash
# Reuse the checked artifact, never one of the individual build job outputs.
set -euo pipefail
run=$1
host=$2
asset=$3
pin=$4
commit=$5
out=$6
repo=$7
[[ "$repo" == voyemu/voyemu || "$repo" == voyemu/voyemu-deps ]]
[[ "$run" =~ ^[0-9]+$ && "$asset" == "qnx-host-$host.zip" && "$pin" =~ ^[0-9a-f]{64}$ ]]

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
reader="$(dirname "$0")/qnx-host-json.cmake"
qnx_json() { cmake "$@" -P "$reader"; }

gh api "repos/$repo/actions/runs/$run" > "$work/run.json"
producer=$(qnx_json -DMODE=producer-run "-DFILE=$work/run.json" "-DREPO=$repo")
gh api --paginate --slurp "repos/$repo/actions/runs/$run/artifacts?per_page=100" > "$work/artifacts.json"
name=$(qnx_json -DMODE=checked-artifact "-DFILE=$work/artifacts.json" "-DHOST=$host")

if [[ -z "$name" ]]; then
    echo "Checked $host artifact unavailable in run $run; build once against the pin."
    echo "reused=false" >> "$GITHUB_OUTPUT"
    exit 0
fi

# Only the engine pins of toolchain.json and the Windows executable identity of
# qnx-host.json can be added after the producer run. Require exactly the producer tree for all other inputs.
git fetch --no-tags --depth=1 "https://github.com/$repo.git" "$producer"
git diff --exit-code "$producer" "$commit" -- . ':(exclude)src/app/qnx-host.json' ':(exclude)src/app/toolchain.json'
for manifest in qnx-host:recipe toolchain:toolchain; do
    git show "$producer:src/app/${manifest%%:*}.json" > "$work/producer.json"
    git show "$commit:src/app/${manifest%%:*}.json" > "$work/release.json"
    qnx_json "-DMODE=${manifest#*:}-match" "-DBEFORE=$work/producer.json" "-DAFTER=$work/release.json"
done

gh run download "$run" --repo "$repo" --name "$name" --dir "$out"
qnx_json -DMODE=build-receipt "-DFILE=$out/build.json" "-DCOMMIT=$producer" "-DASSET=$asset" "-DSHA256=$pin"
qnx_json -DMODE=verification-receipt "-DFILE=$out/verification.json" "-DCOMMIT=$producer" "-DHOST=$host" "-DSHA256=$pin"
printf '%s  %s\n' "$pin" "$out/$asset" | sha256sum -c -
echo "reused=true" >> "$GITHUB_OUTPUT"

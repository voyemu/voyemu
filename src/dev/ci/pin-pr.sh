#!/bin/bash
# Opens a pull request in voyemu/voyemu that sets the pins of a published voyemu-deps release.
# Usage: pin-pr.sh PRODUCT TAG PATH...
# PRODUCT is a checkout of the main branch of voyemu/voyemu; each PATH is a jq path of
# src/app/toolchain.json, such as .javaRuntime.assets. The values of the paths in the checkout of the
# tag, the current directory, replace those of PRODUCT on the branch pins/TAG. Every URL below a path
# must name an asset of the release TAG. Without a change no pull request is opened. GH_TOKEN must
# allow pushing to voyemu/voyemu and opening pull requests there.
set -euo pipefail
product=${1:?product checkout required}
tag=${2:?release tag required}
shift 2
(( $# )) || { echo "At least one pin path is required" >&2; exit 2; }
base="https://github.com/voyemu/voyemu-deps/releases/download/$tag/"
manifest=src/app/toolchain.json
target="$product/$manifest"
for path in "$@"; do
    value=$(jq -c "$path" "$manifest")
    [[ "$value" != null ]] || { echo "$path is not pinned in $manifest" >&2; exit 1; }
    # Each URL below the path names an asset of this release.
    while read -r url; do
        [[ "$url" == "$base"* ]] || { echo "$path pins $url outside the release $tag" >&2; exit 1; }
    done < <(jq -r "$path | .. | objects | select(has(\"url\")) | .url" "$manifest")
    jq --indent 4 --argjson value "$value" "$path = \$value" "$target" > "$target.new"
    mv "$target.new" "$target"
done
git -C "$product" add -A
if git -C "$product" diff --cached --quiet; then
    echo "The main branch already pins $tag"
    exit 0
fi
branch="pins/$tag"
git -C "$product" checkout -B "$branch"
git -C "$product" -c user.name="github-actions[bot]" \
    -c user.email="41898282+github-actions[bot]@users.noreply.github.com" \
    commit -q -m "Pin $tag" -m "Set the pins of the published release https://github.com/voyemu/voyemu-deps/releases/tag/$tag."
git -C "$product" push --force origin "$branch"
if [[ -n "$(gh pr list --repo voyemu/voyemu --head "$branch" --state open --json number --jq '.[]')" ]]; then
    echo "The pull request of $branch is open and updated"
    exit 0
fi
gh pr create --repo voyemu/voyemu --base main --head "$branch" --title "Pin $tag" \
    --body "Sets the pins of the published release https://github.com/voyemu/voyemu-deps/releases/tag/$tag, built and checked against these pins by its workflow."

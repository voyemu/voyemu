#!/bin/bash
# Lists what the mirror of REPO holds for fetch.sh.
# Usage: published.sh REPO OUT
# OUT receives assets.txt, the names of the uploaded assets of the permanent releases mirror-0 to
# mirror-f, and mirror.json, the index of the release mirror, when that release has one. A release
# that does not exist yet holds nothing. GH_TOKEN must allow reading the releases of REPO.
set -euo pipefail
repo=${1:?repository required}
out=${2:?output directory required}
mkdir -p "$out"
: > "$out/assets.txt"
rm -f "$out/mirror.json"
for digit in 0 1 2 3 4 5 6 7 8 9 a b c d e f; do
    gh release view "mirror-$digit" --repo "$repo" > /dev/null 2>&1 || continue
    id=$(gh api "repos/$repo/releases/tags/mirror-$digit" --jq .id)
    gh api --paginate "repos/$repo/releases/$id/assets?per_page=100" \
        --jq '.[] | select(.state == "uploaded") | .name' >> "$out/assets.txt"
done
if gh release view mirror --repo "$repo" > /dev/null 2>&1; then
    gh release download mirror --repo "$repo" --pattern mirror.json --dir "$out"
fi
echo "The mirror holds $(wc -l < "$out/assets.txt") assets"

#!/bin/bash
# Publishes the files that fetch.sh wrote into the permanent mirror releases of REPO.
# Usage: publish.sh REPO OUT
# Each asset <sha256>-<file> of OUT goes to the release mirror-<h>, where h is the first digit of its
# SHA-256, so its URL never changes; then mirror.json, NOTICE.md and the license texts replace the
# index of the release mirror. A missing release is created on the default branch. An uploaded asset
# that is already there, also one that a concurrent run uploaded, must have the size, and when GitHub
# reports it the SHA-256, of the file in OUT, and is kept; an asset that GitHub has not completed, as
# after a broken upload, is deleted and uploaded again. A failed upload, such as an HTTP 404 of a
# release that GitHub has just created or a secondary rate limit, is retried after a growing pause, so
# a rerun completes what a failed run left.
# GH_TOKEN must allow writing releases of REPO. With MIRROR_APP_CLIENT_ID and MIRROR_APP_PRIVATE_KEY,
# the script mints that token from the GitHub App with app-token.sh and mints a new one every 40
# minutes, before the token of an installation expires after an hour.
set -euo pipefail
repo=${1:?repository required}
out=${2:?file directory required}
here=$(cd "$(dirname "$0")" && pwd -P)
retry_pause=${MIRROR_RETRY_PAUSE:-60}
notes="Byte-for-byte copies of the third-party files that Voyemu pins, each named by its SHA-256 and upstream file name and kept in the release mirror-<h> of the first digit <h> of its SHA-256, so its URL never changes. The release mirror holds the index mirror.json with the upstream URL, SHA-256 and license of each file, NOTICE.md with the corresponding source of each asset and LICENSE-<id>.txt with the license texts. No OEM input."

renew=0
token() {
    if [[ -n "${MIRROR_APP_CLIENT_ID:-}" ]] && (( SECONDS >= renew )); then
        GH_TOKEN=$(bash "$here/app-token.sh" "$repo")
        export GH_TOKEN
        renew=$((SECONDS + 2400))
    fi
}

release_id() {
    local tag=$1
    if ! gh release view "$tag" --repo "$repo" > /dev/null 2>&1; then
        # A concurrent run may create the release first.
        gh release create "$tag" --repo "$repo" --latest=false --title "$tag" --notes "$notes" > /dev/null ||
            gh release view "$tag" --repo "$repo" > /dev/null
    fi
    gh api "repos/$repo/releases/tags/$tag" --jq .id
}

# The asset NAME of the release ID as "id<TAB>state<TAB>size<TAB>digest", or nothing.
asset() {
    gh api --paginate "repos/$repo/releases/$1/assets?per_page=100" \
        --jq ".[] | select(.name == \"$2\") | [(.id | tostring), .state, (.size | tostring), (.digest // \"\")] | @tsv"
}

matches() {
    local size=$1 digest=$2 file=$3
    [[ "$size" == "$(stat -c %s "$file")" ]] || return 1
    [[ -z "$digest" || "$digest" == "sha256:$(sha256sum "$file" | cut -d' ' -f1)" ]]
}

uploaded=0
declare -A ids
while read -r name; do
    file="$out/$name"
    tag="mirror-${name:0:1}"
    for attempt in 1 2 3 4 5 6; do
        token
        [[ -n "${ids[$tag]:-}" ]] || ids[$tag]=$(release_id "$tag")
        row=$(asset "${ids[$tag]}" "$name")
        if [[ -n "$row" ]]; then
            IFS=$'\t' read -r id state size digest <<< "$row"
            if [[ "$state" == uploaded ]]; then
                matches "$size" "$digest" "$file" || { echo "Published $name differs from $file" >&2; exit 1; }
                break
            fi
            echo "Deleting the incomplete asset $name"
            gh api -X DELETE "repos/$repo/releases/assets/$id" > /dev/null || true
        fi
        if gh release upload "$tag" --repo "$repo" "$file"; then
            uploaded=$((uploaded + 1))
            # Stay below the hourly limit of content-creating requests.
            sleep "${MIRROR_UPLOAD_PAUSE:-8}"
            break
        fi
        (( attempt < 6 )) || { echo "Upload of $name failed" >&2; exit 1; }
        # A new release becomes writable and a secondary rate limit clears within minutes.
        sleep $((retry_pause * attempt))
    done
done < <(cd "$out" && ls | grep -E '^[0-9a-f]{64}-' | LC_ALL=C sort || true)
echo "Uploaded $uploaded assets"

# The index goes last, so it never names an asset that is not published.
token
release_id mirror > /dev/null
gh release upload mirror --repo "$repo" --clobber "$out/mirror.json" "$out/NOTICE.md" "$out"/LICENSE-*.txt
echo "Updated the index of the mirror"

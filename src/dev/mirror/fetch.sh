#!/bin/bash
# Downloads the files of a mirror manifest that the mirror lacks and the license texts, and checks
# each SHA-256.
# Usage: fetch.sh MANIFEST OUT [PUBLISHED]
# PUBLISHED, which published.sh writes, is a directory with assets.txt, the names of the assets of
# the mirror releases, and optionally mirror.json, the index of the files published before, and
# earlier.txt, the name and URL of each asset of the earlier mirror releases: a missing file that an
# earlier release holds is copied from there, and from its upstream URL only when that copy fails. OUT
# receives every non-empty file of MANIFEST that assets.txt does not name under its asset name,
# LICENSE-<id>.txt for each license, mirror.json, the index of the earlier index and MANIFEST
# together, and NOTICE.md with the upstream URL, license and source of each asset of that index.
# Gitiles serves a ?format=TEXT file as base64 of its pinned bytes, so such a file is decoded before
# the check. GitHub refuses empty release assets: an empty file is checked but not written, and
# loaders create empty pinned files without a download.
set -euo pipefail
manifest=${1:?manifest required}
out=${2:?output directory required}
published=${3:-}
empty=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
downloader="$(cd "$(dirname "$0")/../toolchains" && pwd -P)/pinned-download.cmake"
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
touch "$work/assets.txt" "$work/earlier.txt"
echo '{"schema": 1, "licenses": {}, "files": []}' > "$work/previous.json"
if [[ -n "$published" ]]; then
    cp "$published/assets.txt" "$work/assets.txt"
    [[ ! -f "$published/mirror.json" ]] || cp "$published/mirror.json" "$work/previous.json"
    [[ ! -f "$published/earlier.txt" ]] || cp "$published/earlier.txt" "$work/earlier.txt"
fi
# The index keeps every file published before, so its notice covers every asset of the releases.
jq --indent 4 -s '{schema: 1, licenses: (.[0].licenses + .[1].licenses),
    files: (.[0].files + .[1].files | unique_by([.name, .url]))}' \
    "$work/previous.json" "$manifest" > "$work/index.json"

# Every file goes through the shared pinned download, which retries transient failures, HTTP 429 and
# server errors such as the 618 of busy GitHub downloads. It checks the SHA-256 itself except for a
# gitiles text file, whose base64 is decoded here first.
fetch() {
    local url=$1 sha=$2 target=$3 header=()
    [[ "$url" == https://* ]] || { echo "Not an HTTPS URL: $url" >&2; return 1; }
    [[ "$url" != https://ghcr.io/v2/homebrew/core/* ]] || header=("-DHEADER=Authorization: Bearer QQ==")
    rm -f "$work/download"
    if [[ "$url" == https://android.googlesource.com/* && "$url" == *'?format=TEXT' ]]; then
        # Gitiles throttles bursts of blob requests from one runner.
        sleep "${MIRROR_GITILES_PAUSE:-1}"
        cmake "-DURL=$url" -DSHA256= "-DFILE=$work/encoded" -P "$downloader"
        base64 -d < "$work/encoded" > "$work/download"
    else
        cmake "-DURL=$url" "-DSHA256=$sha" "-DFILE=$work/download" "${header[@]}" -P "$downloader"
    fi
    local actual
    actual=$(sha256sum "$work/download" | cut -d' ' -f1)
    [[ "$actual" == "$sha" ]] || { echo "SHA-256 mismatch for $url: $actual, pinned $sha" >&2; return 1; }
    mv "$work/download" "$target"
}

while IFS=$'\t' read -r id url sha; do
    [[ "$id" =~ ^[A-Za-z0-9.+-]+$ ]] || { echo "Invalid license id $id" >&2; exit 1; }
    fetch "$url" "$sha" "$out/LICENSE-$id.txt"
done < <(jq -r '.licenses | to_entries[] | [.key, .value.url, .value.sha256] | @tsv' "$work/index.json")

{
    echo "# Mirrored third-party files"
    echo
    echo "Each asset is a byte-for-byte copy of its upstream file, named by its SHA-256 and upstream file name, in the release mirror-<h>, where <h> is the first digit of its SHA-256. LICENSE-<id>.txt holds the text of each license; the archives keep their own notices. For a binary under a copyleft license, the source column names where its upstream publisher offers the corresponding source. Empty files are not published; Voyemu creates them without a download."
    echo
    echo "| Asset | Upstream URL | License | Source |"
    echo "| --- | --- | --- | --- |"
} > "$out/NOTICE.md"
fetched=0
while IFS=$'\t' read -r name url sha license source; do
    [[ "$name" =~ ^[0-9a-f]{64}-[A-Za-z0-9._-]+$ && "$name" == "$sha-"* ]] || { echo "Invalid asset name $name" >&2; exit 1; }
    if grep -qxF "$name" "$work/assets.txt"; then
        :
    elif [[ "$sha" == "$empty" ]]; then
        # An empty file of the earlier index that the manifest no longer lists was checked before.
        if jq -e --arg url "$url" 'any(.files[]; .url == $url)' "$manifest" > /dev/null; then
            fetch "$url" "$sha" "$work/empty"
        fi
    elif [[ -f "$out/$name" ]]; then
        # Another upstream URL of the same file: check it, keep one asset.
        fetch "$url" "$sha" "$work/same"
    else
        earlier=$(awk -F '\t' -v name="$name" '$1 == name { print $2; exit }' "$work/earlier.txt")
        if [[ -z "$earlier" ]] || ! fetch "$earlier" "$sha" "$out/$name"; then
            fetch "$url" "$sha" "$out/$name"
        fi
        fetched=$((fetched + 1))
    fi
    printf '| %s | %s | %s | %s |\n' "$name" "$url" "$license" "$source" >> "$out/NOTICE.md"
done < <(jq -r '.files[] | [.name, .url, .sha256, .license, (.source // "")] | @tsv' "$work/index.json")
cp "$work/index.json" "$out/mirror.json"
echo "Fetched $fetched files that the mirror lacks into $out"

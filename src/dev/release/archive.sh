#!/bin/bash
# Builds the release archive of one host: the launcher and notices/ that
# `cmake --install BUILD --component Runtime --prefix STAGE` installs, and profiles/ and the root texts
# of the HEAD commit under the top-level directory voyemu-VERSION. Entries are sorted by path with fixed modes,
# numeric owners and the release date or SOURCE_DATE_EPOCH. Runs on Linux with git, GNU tar and xz.
# Usage: archive.sh VERSION HOST STAGE OUTPUT
set -euo pipefail
version=${1:?version required}
host=${2:?host required}
stage=$(cd "${3:?Runtime install directory required}" && pwd -P)
output=${4:?output directory required}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$ ]] || { echo "Invalid version $version" >&2; exit 1; }
case "$host" in
    macos-arm64 | linux-x64) launcher=voyemu ;;
    *) echo "Unknown host $host" >&2; exit 1 ;;
esac
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
if [[ -n ${SOURCE_DATE_EPOCH:-} ]]; then
    [[ "$SOURCE_DATE_EPOCH" =~ ^[0-9]+$ ]] || { echo "Invalid SOURCE_DATE_EPOCH" >&2; exit 1; }
    epoch=$((10#$SOURCE_DATE_EPOCH))
else
    release_date=$(git -C "$project" show HEAD:src/app/CMakeLists.txt |
        sed -n 's/^set(VOYEMU_RELEASE_DATE "\([0-9-]*\)")$/\1/p')
    [[ "$release_date" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}$ ]] ||
        { echo "No VOYEMU_RELEASE_DATE in src/app/CMakeLists.txt" >&2; exit 1; }
    epoch=$(date -u -d "$release_date" +%s)
fi
name="voyemu-$version"
file="voyemu-$version-$host.tar.xz"
source "$(dirname "$0")/../scratch.sh"
mkdir -p "$output"
output=$(cd "$output" && pwd -P)
work=$(mktemp -d "$scratch/release-archive.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
tree="$work/$name"
mkdir "$tree"
cp "$stage/$launcher" "$tree/$launcher"
cp -R "$stage/notices" "$tree/notices"
git -C "$project" archive --format=tar HEAD profiles README.md README.ru.md LICENSE CHANGELOG.md \
    CHANGELOG.ru.md SECURITY.md SECURITY.ru.md | tar -C "$tree" -xf -
find "$tree" -type d -exec chmod 755 {} +
find "$tree" -type f -exec chmod 644 {} +
chmod 755 "$tree/$launcher"
cd "$work"
archive="$output/$file"
find "$name" | LC_ALL=C sort > entries
tar --create --format=gnu --no-recursion --owner=0 --group=0 --numeric-owner --mtime="@$epoch" \
    --files-from=entries | xz --threads=1 > "$archive.part"
mv "$archive.part" "$archive"
(cd "$output" && sha256sum "$file" > "$file.sha256")
echo "$archive"

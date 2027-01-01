#!/bin/bash
# Builds the release archive of one host: the launcher and notices/ that
# `cmake --install BUILD --component Runtime --prefix STAGE` installs, and profiles/ and the root texts
# of the HEAD commit under the top-level directory voyemu-VERSION. Entries are sorted, in the zip by path
# components, directories have mode 755, files 644 and the launcher 755, owner and group are 0, and every
# time is 00:00 UTC of the VOYEMU_RELEASE_DATE of src/app/CMakeLists.txt in HEAD, or SOURCE_DATE_EPOCH
# when it is set, in the zip in the 2-second steps of a DOS time, so a rerun writes the same bytes.
# OUTPUT receives voyemu-VERSION-HOST.tar.xz for macos-arm64 and linux-x64 or voyemu-VERSION-HOST.zip for
# windows-x64 and its .sha256 file. The Windows ZIP uses the pinned JDK from PATH; the Unix
# archives use GNU tar and xz on Linux.
# Usage: archive.sh VERSION HOST STAGE OUTPUT
set -euo pipefail
version=${1:?version required}
host=${2:?host required}
stage=$(cd "${3:?Runtime install directory required}" && pwd -P)
output=${4:?output directory required}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$ ]] || { echo "Invalid version $version" >&2; exit 1; }
case "$host" in
    macos-arm64 | linux-x64) launcher=voyemu extension=tar.xz ;;
    windows-x64) launcher=voyemu.exe extension=zip ;;
    *) echo "Unknown host $host" >&2; exit 1 ;;
esac
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
native_windows=false
case "$(uname -s)" in MINGW* | MSYS*) native_windows=true ;; esac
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
file="voyemu-$version-$host.$extension"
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
if ! "$native_windows"; then
    find "$tree" -type d -exec chmod 755 {} +
    find "$tree" -type f -exec chmod 644 {} +
    chmod 755 "$tree/$launcher"
fi
cd "$work"
archive="$output/$file"
if [[ "$extension" == tar.xz ]]; then
    find "$name" | LC_ALL=C sort > entries
    tar --create --format=gnu --no-recursion --owner=0 --group=0 --numeric-owner --mtime="@$epoch" \
        --files-from=entries | xz --threads=1 > "$archive.part"
else
    # The ZIP packer of every published ZIP writes file entries only, ordered by path components.
    mkdir zip
    mv "$name" zip/
    java "$project/src/dev/release/WindowsReleaseZip.java" "$work/zip" "$archive.part" \
        "$((epoch - epoch % 2))"
fi
mv "$archive.part" "$archive"
(cd "$output" && sha256sum "$file" > "$file.sha256")
echo "$archive"

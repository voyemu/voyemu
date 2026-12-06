#!/bin/bash
set -euo pipefail
# Runs the real mirror fetch script against a manifest of fixture URLs served by a recording double of
# the shared pinned download, which has its own test.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/mirror-fetch.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/served" "$work/src/dev/mirror" "$work/src/dev/toolchains"
cp "$project/src/dev/mirror/fetch.sh" "$work/src/dev/mirror/"
script="$work/src/dev/mirror/fetch.sh"
cat > "$work/src/dev/toolchains/pinned-download.cmake" << 'EOF'
# Serves $SERVED/<SHA-1 of the URL>, records each URL and checks a given SHA-256.
file(APPEND "$ENV{CURL_LOG}" "${URL}\n")
string(SHA1 key "${URL}")
file(COPY_FILE "$ENV{SERVED}/${key}" "${FILE}")
file(SHA256 "${FILE}" actual)
if(NOT SHA256 STREQUAL "" AND NOT actual STREQUAL SHA256)
    file(REMOVE "${FILE}")
    message(FATAL_ERROR "Download of ${URL} differs from its pin: ${actual}")
endif()
EOF
export SERVED="$work/served" CURL_LOG="$work/curl.log" MIRROR_GITILES_PAUSE=0
serve() { printf '%s' "$2" > "$work/served/$(printf %s "$1" | sha1sum | cut -d' ' -f1)"; }
sha() { printf '%s' "$1" | sha256sum | cut -d' ' -f1; }
tool=https://example.invalid/releases/tool-1.0.tar.gz
blob='https://android.googlesource.com/platform/build/+/0123/target/m4?format=TEXT'
again=https://example.invalid/other/tool-1.0.tar.gz
empty='https://android.googlesource.com/platform/build/+/0123/MODULE_LICENSE_MIT?format=TEXT'
license=https://example.invalid/spdx/MIT.txt
serve "$tool" "tool bytes"
serve "$again" "tool bytes"
serve "$blob" "$(printf 'm4 bytes' | base64)"
serve "$empty" ""
serve "$license" "MIT text"
manifest() {
    cat << EOF
{
    "schema": 1,
    "licenses": {"MIT": {"url": "$license", "sha256": "$(sha "MIT text")"}},
    "files": [
        {"name": "$(sha "tool bytes")-tool-1.0.tar.gz", "url": "$tool", "sha256": "$1", "license": "MIT"},
        {"name": "$(sha "tool bytes")-tool-1.0.tar.gz", "url": "$again", "sha256": "$(sha "tool bytes")", "license": "MIT"},
        {"name": "$(sha "m4 bytes")-m4", "url": "$blob", "sha256": "$(sha "m4 bytes")", "license": "MIT", "source": "https://example.invalid/m4-src"},
        {"name": "$(sha "")-MODULE_LICENSE_MIT", "url": "$empty", "sha256": "$(sha "")", "license": "MIT"}
    ]
}
EOF
}
manifest "$(sha "tool bytes")" > "$work/mirror.json"
bash "$script" "$work/mirror.json" "$work/out" > /dev/null
cmp <(printf 'tool bytes') "$work/out/$(sha "tool bytes")-tool-1.0.tar.gz"
echo "PASS file named by its SHA-256 and upstream file name"
cmp <(printf 'm4 bytes') "$work/out/$(sha "m4 bytes")-m4"
echo "PASS gitiles text decoded to the pinned bytes"
[[ ! -e "$work/out/$(sha "")-MODULE_LICENSE_MIT" ]] && grep -qF "$empty" "$work/curl.log"
echo "PASS empty file checked and not published"
grep -qF "$again" "$work/curl.log"
[[ $(find "$work/out" -name '*-tool-1.0.tar.gz' | wc -l) == 1 ]]
echo "PASS second upstream URL of a file checked, one asset"
cmp <(printf 'MIT text') "$work/out/LICENSE-MIT.txt"
grep -qF "| $(sha "m4 bytes")-m4 | $blob | MIT | https://example.invalid/m4-src |" "$work/out/NOTICE.md"
[[ "$(jq -cS '.files | sort_by(.name, .url)' "$work/mirror.json")" == "$(jq -cS '.files' "$work/out/mirror.json")" ]]
echo "PASS license text, notice and index"
# The upstream host now serves other bytes for the pinned file.
serve "$tool" "other bytes"
if bash "$script" "$work/mirror.json" "$work/mismatch" > "$work/mismatch.log" 2>&1; then
    echo "FAIL accepted a file that differs from its SHA-256" >&2
    exit 1
fi
grep -q "differs from" "$work/mismatch.log"
echo "PASS SHA-256 mismatch"
# The mirror already holds the file that upstream now serves differently, and an earlier index lists
# a file that the manifest dropped.
old=https://example.invalid/releases/old-0.9.tar.gz
mkdir -p "$work/published"
printf '%s\n' "$(sha "tool bytes")-tool-1.0.tar.gz" "$(sha "old bytes")-old-0.9.tar.gz" > "$work/published/assets.txt"
printf '{"schema": 1, "licenses": {}, "files": [{"name": "%s", "url": "%s", "sha256": "%s", "license": "MIT"}]}\n' \
    "$(sha "old bytes")-old-0.9.tar.gz" "$old" "$(sha "old bytes")" > "$work/published/mirror.json"
: > "$work/curl.log"
bash "$script" "$work/mirror.json" "$work/missing" "$work/published" > /dev/null
[[ ! -e "$work/missing/$(sha "tool bytes")-tool-1.0.tar.gz" ]] && ! grep -qF "$tool" "$work/curl.log"
cmp <(printf 'm4 bytes') "$work/missing/$(sha "m4 bytes")-m4"
echo "PASS only files that the mirror lacks downloaded"
grep -qF "| $(sha "old bytes")-old-0.9.tar.gz | $old | MIT |" "$work/missing/NOTICE.md"
grep -qF "| $(sha "tool bytes")-tool-1.0.tar.gz | $tool | MIT |" "$work/missing/NOTICE.md"
jq -e --arg url "$old" 'any(.files[]; .url == $url)' "$work/missing/mirror.json" > /dev/null
echo "PASS index and notice keep the files published before"
# An earlier mirror release holds a file whose upstream host no longer serves it.
copy=https://example.invalid/voyemu-deps/releases/download/mirror-01234567/$(sha "m4 bytes")-m4
serve "$copy" "m4 bytes"
serve "$blob" "gone"
printf '%s\t%s\n' "$(sha "m4 bytes")-m4" "$copy" > "$work/published/earlier.txt"
: > "$work/curl.log"
bash "$script" "$work/mirror.json" "$work/earlier" "$work/published" > /dev/null
cmp <(printf 'm4 bytes') "$work/earlier/$(sha "m4 bytes")-m4" && ! grep -qF "$blob" "$work/curl.log"
echo "PASS a file of an earlier mirror release copied from there"
# A copy that the earlier release no longer serves leaves the upstream URL.
serve "$blob" "$(printf 'm4 bytes' | base64)"
rm "$work/served/$(printf %s "$copy" | sha1sum | cut -d' ' -f1)"
bash "$script" "$work/mirror.json" "$work/upstream" "$work/published" > /dev/null 2>&1
cmp <(printf 'm4 bytes') "$work/upstream/$(sha "m4 bytes")-m4"
echo "PASS upstream URL when the earlier copy fails"

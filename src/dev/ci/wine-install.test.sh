#!/bin/bash
set -euo pipefail
# Run the installer with doubles for host identity, downloads, checksums, APT and Wine.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
source "$(dirname "$0")/../scratch.sh"
work=$(mktemp -d "$scratch/wine-install.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p bin src/app src/dev/ci src/dev/toolchains
for file in wine-install.sh wine-pins.cmake asset-pin-json.cmake; do
    ln -s "$project/src/dev/ci/$file" "src/dev/ci/$file"
done
# The shared pinned download has its own test; here it records each download and its pin.
cat > src/dev/toolchains/pinned-download.cmake <<'CMAKE'
string(REPLACE "$ENV{PWD}/" "" file "${FILE}")
file(APPEND "$ENV{WINE_FIXTURE_TRACE}" "download <${URL}> <${SHA256}> <${file}>\n")
if("$ENV{WINE_FIXTURE_MODE}" STREQUAL "download-fails")
    message(FATAL_ERROR "Download of ${URL} failed")
endif()
file(WRITE "${FILE}" "deb fixture\n")
CMAKE
export PATH="$work/bin:$PATH"
export WINE_FIXTURE_TRACE="$work/trace" WINE_FIXTURE_MODE=complete WINE_FIXTURE_VERSION='9.0~test1'
cat > mock <<'MOCK'
#!/bin/bash
set -euo pipefail
tool=${0##*/}
{
    printf '%s' "$tool"
    for argument; do printf ' <%s>' "${argument#"$PWD"/}"; done
    printf '\n'
} >> "$WINE_FIXTURE_TRACE"
case "$tool" in
    uname)
        if [[ "$1" == -m ]]; then printf 'x86_64\n'
        elif [[ "$WINE_FIXTURE_MODE" == bad-host ]]; then printf 'Darwin\n'
        else printf 'Linux\n'
        fi
        ;;
    sudo)
        [[ "$WINE_FIXTURE_MODE" != apt-fails ]] || exit 19
        ;;
    dpkg-query)
        if [[ "$WINE_FIXTURE_MODE" == wrong-version ]]; then printf 'wrong'
        else printf '%s' "$WINE_FIXTURE_VERSION"
        fi
        ;;
    wine)
        [[ "$WINE_FIXTURE_MODE" != wine-fails ]] || exit 71
        printf 'wine-fixture-version\n'
        ;;
esac
MOCK
chmod +x mock
for tool in uname sudo dpkg-query wine; do
    ln -s ../mock "bin/$tool"
done
sha1=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
sha2=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
url1=https://example.invalid/pool/alpha.deb
url2=https://example.invalid/pool/beta.deb
directory='.local/toolchains'
write_pins() {
    printf '{"developerTools":{"linuxBuild":{"wine":{"version":"%s","directory":"%s","packages":[%s]}}}}\n' \
        "$WINE_FIXTURE_VERSION" ".local/unused path" "$1" > src/app/toolchain.json
}
first="{\"name\":\"alpha\",\"url\":\"$url1\",\"sha256\":\"$sha1\"}"
second="{\"name\":\"beta\",\"url\":\"$url2\",\"sha256\":\"$sha2\"}"
write_pins "$first,$second"
run() {
    : > "$WINE_FIXTURE_TRACE"
    WINE_FIXTURE_MODE=$1 bash src/dev/ci/wine-install.sh > stdout 2> stderr
}
reject() {
    local status
    if run "$1"; then
        printf 'FAIL accepted %s\n' "$1" >&2
        exit 1
    else
        status=$?
    fi
    test "$status" = "$2"
    test ! -s stdout
    test "$(tail -n 1 "$WINE_FIXTURE_TRACE")" = "$3"
    printf 'PASS reject %s\n' "$1"
}
run complete
cat > expected <<EOF
uname <-s>
uname <-m>
download <$url1> <$sha1> <$directory/archive-$sha1.deb>
download <$url2> <$sha2> <$directory/archive-$sha2.deb>
sudo <apt-get> <update>
sudo <apt-get> <install> <-y> <--no-install-recommends> <$directory/archive-$sha1.deb> <$directory/archive-$sha2.deb>
dpkg-query <--show> <--showformat=\${Version}> <alpha>
dpkg-query <--show> <--showformat=\${Version}> <beta>
wine <--version>
EOF
cmp expected "$WINE_FIXTURE_TRACE"
printf 'wine-fixture-version\n' | cmp - stdout
test ! -s stderr
printf 'PASS pinned downloads, checksums, APT and package versions\n'
reject bad-host 1 'uname <-s>'
reject download-fails 1 "download <$url1> <$sha1> <$directory/archive-$sha1.deb>"
reject apt-fails 19 'sudo <apt-get> <update>'
reject wrong-version 1 'dpkg-query <--show> <--showformat=${Version}> <alpha>'
reject wine-fails 71 'wine <--version>'
write_pins ""
reject empty-package-array 1 'uname <-m>'
write_pins "$first,{\"name\":\"beta\",\"url\":false,\"sha256\":\"$sha2\"}"
reject malformed-tail 1 'uname <-m>'
write_pins "$first,{\"name\":\"be\\tta\",\"url\":\"$url2\",\"sha256\":\"$sha2\"}"
reject escaped-tab-in-package 1 'uname <-m>'
write_pins "${first/$sha1/abcd}"
reject short-digest 1 'uname <-m>'

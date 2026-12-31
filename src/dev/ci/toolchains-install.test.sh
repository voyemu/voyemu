#!/bin/bash
set -euo pipefail
# Exercise the POSIX bootstrap with local downloads, a real digest check and no jq.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
source "$(dirname "$0")/../scratch.sh"
work=$(mktemp -d "$scratch/toolchains-install.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p bin src/dev/ci src/dev/toolchains src/app/{api,platform} src/guest/qnx src/prepare
cp "$project"/src/dev/ci/{toolchains.sh,toolchain-pins.cmake,asset-pin-json.cmake} src/dev/ci/
# The developer tool installer and the shared pinned download have their own tests; here they record
# the tools that the set requests and the downloads it makes.
printf 'file(APPEND "$ENV{CALLS}" "install ${TOOLS}\n")\n' > src/dev/toolchains/install.cmake
cp "$project/src/dev/toolchains/download.cmake" src/dev/toolchains/
cat > src/dev/toolchains/pinned-download.cmake <<'CM'
cmake_minimum_required(VERSION 3.19)
file(APPEND "$ENV{CALLS}" "download ${URL} ${SHA256} ${FILE}\n")
include("${CMAKE_CURRENT_LIST_DIR}/download.cmake")
if(URL MATCHES "^https://fixture[.]invalid/([^/]+)$")
    set(URL "file://${CMAKE_CURRENT_BINARY_DIR}/fixture/${CMAKE_MATCH_1}")
elseif(NOT URL MATCHES "^file://")
    message(FATAL_ERROR "Unexpected transport")
endif()
pinned_download("${URL}" "${SHA256}" "${CMAKE_CURRENT_BINARY_DIR}/${FILE}")
CM
for tool in cmake dirname mkdir mktemp mv rm rmdir shasum base64 cmp wc stat chmod; do
    ln -s "$(command -v "$tool")" "bin/$tool"
done
if PATH="$work/bin" command -v jq >/dev/null; then
    echo "jq unexpectedly available" >&2
    exit 1
fi

export CALLS="$work/calls"
mkdir fixture
hash() {
    printf '%s' "$1" > "fixture/$1"
    local digest
    digest=$(shasum -a 256 "fixture/$1")
    printf '%s' "${digest%% *}"
}
sha=$(hash library.jar)
platform=$(hash android.jar)
d8=$(hash d8.jar)
apk=$(hash apksigner.jar)
printf '{"libraries":{"d8":{"sha256":"%s"},"apksigner":{"sha256":"%s"}}}\n' "$d8" "$apk" > src/prepare/toolchain.json
pin() {
    printf '{"url":"https://fixture.invalid/%s","sha256":"%s"}' "$1" "$(hash "$1")"
}
host_tool() {
    printf '{"url":"https://fixture.invalid/%s","sha256":"%s","directory":".local/toolchains/%s"}' \
        "$1" "$sha" "$2"
}
host=$(printf '{"zig":%s,"cmake":%s,"ninja":%s,"jdk":%s,"ccache":%s}' \
    "$(host_tool zig.tar.xz zig)" "$(host_tool cmake.tar.gz cmake)" \
    "$(host_tool ninja.zip ninja)" "$(host_tool jdk.tar.gz jdk)" "$(host_tool ccache.tar.gz ccache)")
sdk=$(printf '{"buildTools":%s,"platform":%s,"ndk":%s,"cmake":%s}' \
    "$(pin build-tools.zip)" "$(pin platform.zip)" "$(pin ndk.zip)" "$(pin sdk-cmake.zip)")
printf '{"developerTools":{"linuxBuild":%s,"macosBuild":%s},"sdk":{"buildTools":"36.1.0","compileSdk":34,"platformJar":{"sha256":"%s","bytes":11},"archives":{"linux":%s,"darwin":%s}},"native":{"ndk":"29.0","cmake":"3.22.1"},"signing":{"platform":{"key":%s,"cert":%s}}}\n' \
    "$host" "$host" "$platform" "$sdk" "$sdk" "$(pin key)" "$(pin cert)" > src/app/toolchain.json
printf '{"dependencies":[{"url":"https://fixture.invalid/vendor.zip","archive_sha256":"%s"}]}\n' \
    "$(hash vendor.zip)" > src/app/dependencies.lock.json
printf '{"window_sdl3":%s}\n' "$(pin sdl.tar.gz)" > src/app/platform/component.json
printf '{"http":{"curl":%s,"nghttp2":%s,"mbedtls":%s}}\n' \
    "$(pin curl.tar.xz)" "$(pin nghttp2.tar.gz)" "$(pin mbedtls.tar.bz2)" > src/app/api/component.json
printf '{"headers":{"fixture":%s}}\n' "$(pin header.h)" > src/guest/qnx/component.json
printf '[{"url":"https://fixture.invalid/library.jar","sha256":"%s","filename":"library.jar"}]\n' \
    "$sha" > src/prepare/libraries.json

cat > bin/tar <<'STUB'
#!/bin/bash
printf 'tar %s\n' "$*" >> "$CALLS"
STUB
cat > bin/unzip <<'STUB'
#!/bin/bash
printf 'unzip %s\n' "$*" >> "$CALLS"
if [[ $1 == -q ]]; then
    destination=${!#}/android-ndk-r29
    mkdir -p "$destination/toolchains"
    printf ndk > "$destination/source.properties"
    exit 0
fi
case "$3" in
    '*/lib/d8.jar') printf d8.jar ;;
    '*/lib/apksigner.jar') printf apksigner.jar ;;
    'android-34/android.jar') printf android.jar ;;
    'android-ndk-*/source.properties') printf ndk ;;
    '*/aapt2') printf aapt ;;
    *) exit 2 ;;
esac
STUB
chmod +x bin/{tar,unzip}

run() {
    PATH="$work/bin" /bin/bash src/dev/ci/toolchains.sh "$@"
}
seed_sdk() {
    mkdir -p .local/toolchains/native-sdk/{build-tools/36.1.0,ndk/29.0}
    printf ndk > .local/toolchains/native-sdk/ndk/29.0/source.properties
    printf aapt > .local/toolchains/native-sdk/build-tools/36.1.0/aapt2
    chmod +x .local/toolchains/native-sdk/build-tools/36.1.0/aapt2
}
for set in macos linux; do
    if [[ $set == macos ]]; then
        seed_sdk
        unset GITHUB_ACTIONS GITHUB_WORKSPACE
    else
        # Even a failed SDK preflight creates both parents. They must be
        # usable by the native offline reader despite a group-writable umask.
        if (umask 002; run linux true) > rejected 2> error; then exit 1; fi
        test ! -e .local/toolchains/native-sdk
        for parent in .local .local/toolchains; do
            if [[ $(uname -s) == Darwin ]]; then
                test "$(stat -f %Lp "$parent")" == 700
            else
                test "$(stat -c %a "$parent")" == 700
            fi
        done
        export GITHUB_ACTIONS=true GITHUB_WORKSPACE="$PWD"
    fi
    > "$CALLS"
    run "$set" true > "$set.log"
    for h in "$d8" "$apk" "$sha"; do test -f ".local/toolchains/jar-$h.jar"; done
    test -f ".local/toolchains/jar-$platform.jar"
    test -f ".local/toolchains/archive-$(hash vendor.zip).zip"
    test -f ".local/toolchains/source-$(hash header.h)"
    test -f ".local/toolchains/archive-$(hash mbedtls.tar.bz2).tar.bz2"
    test -f ".local/toolchains/archive-$(hash key).blob"
    test -f ".local/toolchains/archive-$(hash ndk.zip).blob"
    expected=build
    [[ "$set" == linux ]] && expected=build,test,package,clangTidy
    test "$(head -n 1 "$CALLS")" == "install $expected"
    > "$CALLS"
    run "$set" true > "$set-again.log"
    if grep -q '^unzip .*jar' "$CALLS"; then exit 1; fi
    test ! -e .local/toolchains/downloads
    test ! -e .local/toolchains/java-sdk
    printf bad > ".local/toolchains/jar-$d8.jar"
    if run "$set" true > rejected 2> error; then echo "corrupt d8 accepted" >&2; exit 1; fi
    [[ $(cat ".local/toolchains/jar-$d8.jar") == bad ]] || { echo "corrupt d8 replaced" >&2; exit 1; }
    rm -rf .local
done
mkdir -p profiles/common-qinggan-09/components/kernel
printf '{"abi":"x86_64","android_api":28,"source":{"url":"https://fixture.invalid/kernel.tar.gz","content_sha256":"%s"}}\n' "$sha" \
    > profiles/common-qinggan-09/components/kernel/component.json
export GITHUB_ACTIONS=true GITHUB_WORKSPACE="$PWD"
for pass in cold cached; do
    > "$CALLS"
    run kernel-qinggan-09 > "kernel-$pass.log"
    test ! -e .local/toolchains/downloads
    test -f ".local/toolchains/archive-$(hash ndk.zip).blob"
    test ! -e ".local/toolchains/kernel-source-$sha.tar.gz"
done
rm -rf .local

unset GITHUB_ACTIONS GITHUB_WORKSPACE
export GITHUB_PATH="$work/github-path" GITHUB_ENV="$work/github-env"
> "$CALLS"
run --env macos
printf '%s\n' "$PWD/.local/toolchains/cmake/CMake.app/Contents/bin" \
    "$PWD/.local/toolchains/ninja" "$PWD/.local/toolchains/ccache" \
    "$PWD/.local/toolchains/jdk/Contents/Home/bin" | cmp - "$GITHUB_PATH"
printf 'JAVA_HOME=%s\n' "$PWD/.local/toolchains/jdk/Contents/Home" | cmp - "$GITHUB_ENV"
test ! -s "$CALLS"

# Same bytes as another logical role use one JAR. Incompatible roles must stop
# plan construction before the developer installer or any fetch can run.
printf '[{"url":"https://fixture.invalid/d8.jar","sha256":"%s","filename":"library.jar"}]\n' "$d8" > src/prepare/libraries.json
run lint > same-pin.log
[[ -f .local/toolchains/jar-$d8.jar && ! -e .local/toolchains/java ]]
if grep -q '^unzip .*d8.jar' "$CALLS"; then exit 1; fi
rm -rf .local
> "$CALLS"
printf '[{"url":"https://fixture.invalid/android.jar","sha256":"%s","filename":"library.jar"}]\n' "$platform" > src/prepare/libraries.json
run lint > same-platform.log
[[ -f .local/toolchains/jar-$platform.jar ]]
if grep -q '^unzip .*android.jar' "$CALLS"; then exit 1; fi
rm -rf .local
> "$CALLS"
printf '[{"url":"https://fixture.invalid/platform.zip","sha256":"%s","filename":"library.jar"}]\n' "$(hash platform.zip)" > src/prepare/libraries.json
if run lint > rejected 2> error; then exit 1; fi
grep -q 'Conflicting tool addresses' error
test ! -s "$CALLS"
test ! -e .local

# Invalid late source pins fail before the valid host tools can trigger a download.
for bad in '{"http":' '{"http":{"curl":{"url":false}}}'; do
    printf '%s\n' "$bad" > src/app/api/component.json
    if run linux > rejected 2> error; then
        echo "Accepted an invalid bootstrap manifest" >&2
        exit 1
    fi
    test ! -s rejected
    test ! -s "$CALLS"
    test ! -e .local
done
echo "PASS POSIX bootstrap validated every pin before download and installed the fixture inputs without jq"

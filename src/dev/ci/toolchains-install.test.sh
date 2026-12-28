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
printf 'file(APPEND "$ENV{CALLS}" "install ${TOOLS}\\n")\n' > src/dev/toolchains/install.cmake
printf 'file(APPEND "$ENV{CALLS}" "download ${URL} ${SHA256} ${FILE}\\n")\nfile(WRITE "${FILE}" "synthetic archive bytes\\n")\n' \
    > src/dev/toolchains/pinned-download.cmake
for tool in cmake dirname mkdir mktemp mv rm rmdir shasum base64; do
    ln -s "$(command -v "$tool")" "bin/$tool"
done
if PATH="$work/bin" command -v jq >/dev/null; then
    echo "jq unexpectedly available" >&2
    exit 1
fi

export CALLS="$work/calls"
printf 'synthetic archive bytes\n' > payload
digest=$(shasum -a 256 payload)
sha=${digest%% *}
pin() {
    printf '{"url":"https://fixture.invalid/%s","sha256":"%s"}' "$1" "$sha"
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
printf '{"developerTools":{"linuxBuild":%s,"macosBuild":%s},"sdk":{"buildTools":"36.1.0","compileSdk":34,"archives":{"linux":%s,"darwin":%s}},"native":{"ndk":"29.0","cmake":"3.22.1"},"signing":{"platform":{"key":%s,"cert":%s}}}\n' \
    "$host" "$host" "$sdk" "$sdk" "$(pin key)" "$(pin cert)" > src/app/toolchain.json
printf '{"dependencies":[{"url":"https://fixture.invalid/vendor.zip","archive_sha256":"%s"}]}\n' \
    "$sha" > src/app/dependencies.lock.json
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
destination=${!#}
case "$destination" in
    *stage.????????)
        # toolchains.sh unpacks into a per-run mktemp stage next to the destination.
        case "$destination" in
            *java-sdk/build-tools/*.stage.*) mkdir -p "$destination/build-tools/lib" ;;
            *native-sdk/ndk/*.stage.*) mkdir -p "$destination/android-ndk-r29/toolchains" ;;
        esac
        ;;
esac
STUB
chmod +x bin/{tar,unzip}

run() {
    PATH="$work/bin" /bin/bash src/dev/ci/toolchains.sh "$@"
}
check_stages() {
    if compgen -G '.local/toolchains/native-sdk/ndk/*.stage.*' > /dev/null ||
       compgen -G '.local/toolchains/java-sdk/build-tools/*.stage.*' > /dev/null; then
        echo 'Temporary extraction directory left behind' >&2
        exit 1
    fi
}
for set in macos linux; do
    > "$CALLS"
    run "$set" true > "$set.log"
    test -d .local/toolchains/java-sdk/build-tools/36.1.0/lib
    test -d .local/toolchains/java-sdk/platforms/android-34
    test -d .local/toolchains/native-sdk/ndk/29.0/toolchains
    test -f ".local/toolchains/downloads/sources/$sha.zip"
    test -f ".local/toolchains/downloads/sources/$sha.blob"
    test -f ".local/toolchains/downloads/sources/$sha.tar.bz2"
    test -f .local/toolchains/java/libraries/library.jar
    test -f ".local/toolchains/downloads/native/$sha.blob"
    grep -Fxq "download https://fixture.invalid/library.jar $sha .local/toolchains/java/libraries/library.jar" "$CALLS"
    expected=build
    [[ "$set" == linux ]] && expected=build,test,package,clangTidy
    test "$(head -n 1 "$CALLS")" == "install $expected"
    check_stages
    # A restored cache with the same pins unpacks nothing again.
    > "$CALLS"
    run "$set" true > "$set-again.log"
    if grep -q '^unzip' "$CALLS"; then
        echo "Unpacked an installed archive again for $set" >&2
        exit 1
    fi
    test -d .local/toolchains/native-sdk/ndk/29.0/toolchains
    check_stages
    test ! -e .local/toolchains/downloads/ndk.zip
    rm -rf .local
done

# The kernel set extracts just the Linux toolchain from the NDK archive.
mkdir -p profiles/common-qinggan-09/components/kernel
printf '%s\n' '{"abi":"x86_64","android_api":28,"source":{"url":"https://fixture.invalid/kernel.tar.gz","archive_file":".local/toolchains/downloads/kernel.tar.gz"}}' \
    > profiles/common-qinggan-09/components/kernel/component.json
for pass in cold cached; do
    > "$CALLS"
    run kernel-qinggan-09 > "kernel-$pass.log"
    test -d .local/toolchains/native-sdk/ndk/29.0/toolchains
    test ! -e .local/toolchains/downloads/ndk.zip
    check_stages
    if [[ $pass == cold ]]; then
        grep -Fq '*/toolchains/llvm/prebuilt/linux-x86_64/*' "$CALLS"
    elif grep -q '^unzip' "$CALLS"; then
        echo 'Unpacked the installed kernel NDK again' >&2
        exit 1
    fi
done
rm -rf .local

export GITHUB_PATH="$work/github-path" GITHUB_ENV="$work/github-env"
> "$CALLS"
run --env macos
printf '%s\n' "$PWD/.local/toolchains/cmake/CMake.app/Contents/bin" \
    "$PWD/.local/toolchains/ninja" "$PWD/.local/toolchains/ccache" \
    "$PWD/.local/toolchains/jdk/Contents/Home/bin" | cmp - "$GITHUB_PATH"
printf 'JAVA_HOME=%s\n' "$PWD/.local/toolchains/jdk/Contents/Home" | cmp - "$GITHUB_ENV"
test ! -s "$CALLS"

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

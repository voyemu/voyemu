#!/bin/bash
# Installs the pinned tools and source archives of one CI toolchain set into .local/toolchains and
# checks every SHA-256; with --env it only adds the installed tools of the set to GITHUB_PATH and
# GITHUB_ENV. With --cache-key-suffix it prints the selected kernel base identity without installing.
# The CI workflows and the cache refresh workflow share the sets through
# .github/actions/toolchains, so each set has one cache content.
# Usage: src/dev/ci/toolchains.sh [--env | --cache-key-suffix] SET
set -euo pipefail
cd "$(dirname "$0")/../../.."
env_only=false
cache_key_only=false
if [[ "${1:-}" == --env ]]; then
    env_only=true
    shift
elif [[ "${1:-}" == --cache-key-suffix ]]; then
    cache_key_only=true
    shift
fi
set_name=${1:?toolchain set required}
fixture_inputs=${2:-false}
store=.local/toolchains

# The shared pinned download retries transient failures, HTTP 429 and server errors and checks the
# SHA-256; an empty SHA-256 leaves the check to the caller.
fetch() {
    cmake "-DURL=$1" "-DSHA256=$2" "-DFILE=$3" -P src/dev/toolchains/pinned-download.cmake
}

# The runner's CMake reads the pins even before the cache or pinned CMake is available.
read_plan() (
    local mode=$1
    export LC_ALL=C
    set --
    if [[ "$set_name" == kernel-* && "$mode" != env ]]; then
        set -- profiles/*/profile.json
    fi
    cmake -DLOCAL_STORE=ON "-DMODE=$mode" "-DSET_NAME=$set_name" "-DFIXTURE_INPUTS=$fixture_inputs" \
        -P src/dev/ci/toolchain-pins.cmake -- "$@"
)

if $cache_key_only; then
    case "$set_name" in
        kernel-qinggan-09 | kernel-qinggan-11 | kernel-passion | kernel-qinggan-11-x86_64 | kernel-passion-x86_64) ;;
        *) exit 0 ;;
    esac
else
    case "$set_name" in
        lint | linux | windows-cross | uncrustify | macos | \
        kernel-qinggan-09 | kernel-qinggan-11 | kernel-passion | kernel-qinggan-11-x86_64 | kernel-passion-x86_64) ;;
        *) echo "Unknown toolchain set: $set_name" >&2; exit 2 ;;
    esac
    if [[ "$fixture_inputs" == true ]] && ! $env_only; then
        case "$set_name" in
            linux | macos) ;;
            *) echo "No source-fixture inputs for set: $set_name" >&2; exit 2 ;;
        esac
    fi
fi
if ! command -v cmake > /dev/null; then
    echo "CMake 3.19 or newer is required to read the CI toolchain pins" >&2
    exit 2
fi

if $cache_key_only; then
    read_plan suffix
    exit 0
fi
if $env_only; then
    plan=$(read_plan env)
    while IFS=$'\t' read -r kind directory; do
        case "$kind" in
            path) echo "$PWD/$directory" >> "$GITHUB_PATH" ;;
            java-home) echo "JAVA_HOME=$PWD/$directory" >> "$GITHUB_ENV" ;;
        esac
    done <<< "$plan"
    exit 0
fi

# A failed reader does not leave a partial install plan or start any download.
plan=$(read_plan install)
[[ ! -L .local && ! -L $store ]]
# The launcher refuses group-writable store roots. Do not chmod existing roots.
(umask 077; mkdir -p "$store")
workspace=${VOYEMU_WORK_DIR:-$PWD/.local/work}
[[ $workspace == /* && ! -L $workspace && ! -L $workspace/tmp && $workspace/ != "$PWD/$store/"* ]]
(umask 077; mkdir -p "$workspace/tmp")
[[ $(cd -P "$workspace/tmp" && pwd -P) == "$workspace/tmp" ]]
stage=$(mktemp -d "$workspace/tmp/bootstrap.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT

# A fixture set consumes the SDK, never replaces all or part of a deps installation.
# An independent NDK must be installed by the normal SDK procedure before this step.
check_sdk() {
    local entry=$1 parent=$1
    while [[ $parent != .local ]]; do
        [[ ! -L $parent ]] || exit 1
        parent=${parent%/*}
    done
    [[ -f $entry && ! -e $store/native-sdk.previous && ! -L $store/native-sdk.previous &&
        ! -e $store/native-sdk.replace.json && ! -L $store/native-sdk.replace.json ]] || {
        echo "Complete deps/NDK installation required before fixture bootstrap: $entry" >&2
        exit 1
    }
}
# A clean, single-writer Actions checkout has no host installation. Stage the
# whole fixture SDK there, once, without ever replacing a pre-existing SDK.
sdk=$store/native-sdk
fresh=false
if [[ ${GITHUB_ACTIONS:-} == true && ${GITHUB_WORKSPACE:-} == "$PWD" &&
      ! -e $sdk && ! -L $sdk && ! -e $sdk.previous && ! -L $sdk.previous &&
      ! -e $sdk.replace.json && ! -L $sdk.replace.json ]]; then
    fresh=true
fi
while IFS=$'\t' read -r kind url sha destination member pin size; do
    if $fresh; then continue; fi
    case "$kind" in
        sdk-aapt) check_sdk "$destination" ;;
        fixture-ndk | kernel-ndk) check_sdk "$destination/source.properties" ;;
    esac
done <<< "$plan"
while IFS=$'\t' read -r kind url sha destination member pin size; do
    archive="$store/archive-$sha.blob"
    case "$kind" in
        dev-tools) cmake "-DTOOLS=$url" -P src/dev/toolchains/install.cmake ;;
        file | java-library) fetch "$url" "$sha" "$destination" ;;
        sdk-jar)
            fetch "$url" "$sha" "$archive"
            if [[ ! -e $destination && ! -L $destination ]]; then
                if [[ $member == lib/* ]]; then member="*/$member"; fi
                part=$(mktemp -d "$stage/entry.XXXXXXXX")
                unzip -p "$archive" "$member" > "$part/member"
                # Publish only the selected member, never unzip -o into a shared installation.
                fetch "file://$part/member" "$pin" "$destination"
            else
                # Reuse the download check for link count, mode and digest.
                fetch "file://$PWD/$destination" "$pin" "$destination"
            fi
            [[ -f $destination && ! -L $destination && ! -L ${destination%/*} ]] || exit 1
            digest=$(shasum -a 256 "$destination")
            [[ ${digest%% *} == "$pin" ]] || { echo "SDK member SHA mismatch: $destination" >&2; exit 1; }
            if [[ -n $size ]]; then [[ $(wc -c < "$destination") -eq $size ]] || exit 1; fi
            ;;
        sdk-aapt)
            fetch "$url" "$sha" "$archive"
            if $fresh; then
                destination=$stage/sdk/${destination#"$sdk/"}
                mkdir -p "${destination%/*}"
                unzip -p "$archive" '*/aapt2' > "$destination" || exit 1
                chmod 755 "$destination"
            fi
            [[ -x $destination ]] || exit 1
            unzip -p "$archive" '*/aapt2' | cmp - "$destination" || exit 1
            ;;
        fixture-ndk | kernel-ndk)
            fetch "$url" "$sha" "$archive"
            if $fresh; then
                destination=$stage/sdk/${destination#"$sdk/"}
                mkdir -p "${destination%/*}"
                if [[ $kind == kernel-ndk ]]; then
                    unzip -q "$archive" '*/source.properties' '*/toolchains/llvm/prebuilt/linux-x86_64/*' \
                        '*/prebuilt/linux-x86_64/*' -d "$stage/ndk" || exit 1
                else
                    unzip -q "$archive" -d "$stage/ndk" || exit 1
                fi
                mv "$stage"/ndk/android-ndk-* "$destination" || exit 1
            fi
            unzip -p "$archive" 'android-ndk-*/source.properties' | cmp - "$destination/source.properties" || exit 1
            ;;
        kernel-source)
            # Gitiles bytes are unstable. KernelSource owns tree verification, lock,
            # rejection and publication. Never write an unchecked download over its file.
            [[ ! -L $destination && ( ! -e $destination || -f $destination ) ]] || exit 1
            ;;
        kernel-base)
            fetch "$url" "$sha" "$archive"
            mkdir -p .local/work/kernel/base
            unzip -j -o -q "$archive" '*/kernel-ranchu' '*/ramdisk.img' -d .local/work/kernel/base
            ;;
        *) echo "Invalid toolchain bootstrap record: $kind" >&2; exit 2 ;;
    esac
done <<< "$plan"
if $fresh && [[ -d $stage/sdk ]]; then
    [[ ! -e $sdk && ! -L $sdk ]] || exit 1
    cmake -E rename "$stage/sdk" "$sdk"
fi

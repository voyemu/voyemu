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
downloads=.local/toolchains/downloads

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
    cmake "-DMODE=$mode" "-DSET_NAME=$set_name" "-DFIXTURE_INPUTS=$fixture_inputs" \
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
mkdir -p "$downloads/sources"
while IFS=$'\t' read -r kind url sha destination binary; do
    archive="$downloads/${url##*/}"
    # A row that unpacks an archive records its SHA-256 once it is installed and deletes the
    # archive, so a toolchain cache holds each tool once, and a cache restored from an older key
    # installs only the rows whose pins changed and replaces their earlier content.
    marker=
    case "$kind" in
        lint-* | fixture-* | kernel-ndk | kernel-base)
            marker="$downloads/installed/ci-$kind-$sha"
            if [[ -f "$marker" ]]; then
                rm -f "$archive"
                continue
            fi
            ;;
    esac
    case "$kind" in
        dev-tools)
            # The developer tool installer of every checkout; $url holds its tool list.
            cmake "-DTOOLS=$url" -P src/dev/toolchains/install.cmake
            ;;
        file)
            mkdir -p "$(dirname "$destination")"
            fetch "$url" "$sha" "$destination"
            ;;
        java-library)
            mkdir -p "$(dirname "$destination")"
            fetch "$url" "$sha" "$destination"
            ;;
        lint-build-tools | lint-platform)
            fetch "$url" "$sha" "$archive"
            mkdir -p "$destination"
            if [[ "$kind" == lint-build-tools ]]; then
                unzip -j -o -q "$archive" '*/lib/d8.jar' '*/lib/apksigner.jar' -d "$destination"
            else
                unzip -j -o -q "$archive" '*/android.jar' -d "$destination"
            fi
            ;;
        fixture-build-tools | fixture-ndk)
            fetch "$url" "$sha" "$archive"
            rm -rf "$destination"
            mkdir -p "$destination"
            if [[ "$kind" == fixture-build-tools ]]; then
                stage=$(mktemp -d "${destination}.stage.XXXXXXXX")
                mkdir -p "$stage"
                unzip -o -q "$archive" -d "$stage"
                mv "$stage"/*/* "$destination/"
                rmdir "$stage"/* "$stage"
            else
                stage=$(mktemp -d "${destination}.stage.XXXXXXXX")
                mkdir -p "$stage"
                unzip -o -q "$archive" -d "$stage"
                mv "$stage"/android-ndk-*/* "$destination/"
                rmdir "$stage"/android-ndk-* "$stage"
            fi
            ;;
        fixture-platform)
            fetch "$url" "$sha" "$archive"
            mkdir -p "$destination"
            unzip -j -o -q "$archive" '*/android.jar' -d "$destination"
            ;;
        kernel-ndk)
            fetch "$url" "$sha" "$archive"
            rm -rf "$destination"
            mkdir -p "$(dirname "$destination")"
            stage=$(mktemp -d "${destination}.stage.XXXXXXXX")
            unzip -q "$archive" '*/source.properties' '*/toolchains/llvm/prebuilt/linux-x86_64/*' \
                '*/prebuilt/linux-x86_64/*' -d "$stage"
            mv "$stage"/* "$destination"
            rmdir "$stage"
            rm "$archive"
            ;;
        kernel-source)
            # kernel-tool.sh validates the downloaded source archive against its recipe.
            fetch "$url" "" "$destination"
            ;;
        kernel-base)
            fetch "$url" "$sha" "$archive"
            mkdir -p .local/build/kernel/base
            unzip -j -o -q "$archive" '*/kernel-ranchu' '*/ramdisk.img' -d .local/build/kernel/base
            rm "$archive"
            ;;
        *) echo "Invalid toolchain bootstrap record: $kind" >&2; exit 2 ;;
    esac
    if [[ -n "$marker" ]]; then
        # The unpacked content stays; the archive would only double the size of the cache.
        rm -f "$archive"
        mkdir -p "$downloads/installed"
        : > "$marker"
    fi
done <<< "$plan"

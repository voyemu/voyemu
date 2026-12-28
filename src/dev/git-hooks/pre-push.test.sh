#!/usr/bin/env bash
# Exercise the Git protocol with a small stand-in for the full compiler pass.
set -euo pipefail
hooks=$(cd "$(dirname "$0")" && pwd -P)
source "$(dirname "$0")/../scratch.sh"
work=$(mktemp -d "$scratch/voyemu-pre-push-test.XXXXXXXX")
trap 'rm -rf -- "${work:?}"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=test@example.invalid
export GIT_COMMITTER_NAME=$GIT_AUTHOR_NAME GIT_COMMITTER_EMAIL=$GIT_AUTHOR_EMAIL
export VOYEMU_WORK_DIR="$work"
export TMPDIR="$work/tmp"
mkdir "$TMPDIR"
remote="$work/remote"
git init -q --bare "$remote"
git init -q "$work/local repo"
cd "$work/local repo"
mkdir -p src/app src/dev/checks config
printf '.local/\n' > .gitignore
cp "$hooks/../../app/toolchain.json" src/app/
cp "$hooks/../checks/CheckPlatformMacros.java" src/dev/checks/
touch config/config-platform-{files,macros}.txt
cat > src/dev/checks/checks.cmake <<'CMAKE'
cmake_minimum_required(VERSION 3.22)
execute_process(COMMAND git ls-files --error-unmatch config/config-platform-files.txt
    config/config-platform-macros.txt src/dev/checks/CheckPlatformMacros.java
    COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
execute_process(COMMAND "${JAVA}" src/dev/checks/CheckPlatformMacros.java .
    COMMAND_ERROR_IS_FATAL ANY)
CMAKE
cat > src/app/errorprone.cmake <<'CMAKE'
cmake_minimum_required(VERSION 3.22)
execute_process(COMMAND git ls-files --cached --others --exclude-standard -- *.java
    OUTPUT_VARIABLE files COMMAND_ERROR_IS_FATAL ANY OUTPUT_STRIP_TRAILING_WHITESPACE)
file(READ .local/toolchains/fixture tool)
if(NOT files STREQUAL "Good.java\nsrc/dev/checks/CheckPlatformMacros.java" OR NOT tool STREQUAL "installed")
    message(FATAL_ERROR "wrong inputs: ${files}")
endif()
file(READ Good.java contents)
if(NOT contents STREQUAL "good")
    message(FATAL_ERROR "bad source")
endif()
message(STATUS "fixture passed")
CMAKE
printf bad > Good.java
git add .
git commit -qm Bad
bad=$(git rev-parse HEAD)
printf good > Good.java
git commit -qam Good

push() {
    git -c core.hooksPath="$hooks" push "$remote" "$@" > "$work/log" 2>&1
}
reject() {
    local reason=$1
    shift
    if push "$@"; then
        echo "Unexpected push success: $*" >&2
        exit 1
    fi
    grep -Fq "$reason" "$work/log"
    [[ -z $(ls -A "$TMPDIR" | grep '^pre-push') ]]
}
reject 'install the pinned' HEAD:refs/heads/missing
mkdir -p .local/toolchains
printf installed > .local/toolchains/fixture
reject 'developerTools.' HEAD:refs/heads/no-jdk
ln -s "$hooks"/../../../.local/toolchains/jdk-* .local/toolchains/

# A clean checkout fixes the path, but cannot fix the other tip in the push.
touch src/app/sample_linux.cpp
git add src/app/sample_linux.cpp
git commit -qm Platform
platform=$(git rev-parse HEAD)
git mv src/app/sample_linux.cpp src/app/sample.cpp
git commit -qm Portable
good=$(git rev-parse HEAD)
[[ -z $(git status --porcelain) ]]
reject 'src/app/sample_linux.cpp' HEAD:refs/heads/first "$platform:refs/heads/second"
grep -Fq 'fixture passed' "$work/log"
git switch -q --detach "$platform"
push "$good:refs/heads/portable"
git rm -q --cached config/config-platform-files.txt
missing=$(git commit-tree "$(git write-tree)" -m MissingConfig)
git restore --staged config/config-platform-files.txt
reject 'config/config-platform-files.txt' "$missing:refs/heads/no-config"
git switch -q --detach "$good"
push :refs/heads/portable
reject 'bad source' HEAD:refs/heads/first "$bad:refs/heads/second"
grep -Fq 'fixture passed' "$work/log"
[[ -z $(git -C "$remote" for-each-ref) ]]

# The remote base exists only on the receiver. Neither the dirty index nor
# untracked sources nor the checkout's script belong to the pushed commit.
base=$(git -C "$remote" commit-tree "$(git -C "$remote" mktree </dev/null)" -m Remote)
git -C "$remote" update-ref refs/heads/existing "$base"
printf staged > Good.java
git add Good.java
printf dirty > Good.java
printf dirty > Other.java
printf invalid > src/app/errorprone.cmake
printf invalid > src/dev/checks/checks.cmake
printf invalid > config/config-platform-files.txt
printf invalid > src/app/toolchain.json
cp .git/index "$work/index"
git tag -am Duplicate duplicate
push +HEAD:refs/heads/existing refs/tags/duplicate
[[ $(grep -c 'Platform file check:' "$work/log") == 1 ]]
[[ $(grep -c 'fixture passed' "$work/log") == 1 ]]
[[ $(git -C "$remote" rev-parse refs/heads/existing) == "$good" ]]
cmp .git/index "$work/index"
[[ $(<Good.java) == dirty && $(<Other.java) == dirty ]]

# A rename and then a deletion must each reach the checker.
git mv Good.java Renamed.java
git commit -qm Rename
reject 'wrong inputs' HEAD:refs/heads/rename
git rm -q --cached Renamed.java
git commit -qm Delete
reject 'wrong inputs' HEAD:refs/heads/delete
push :refs/tags/duplicate
[[ -z $(git -C "$remote" tag --list) ]]
[[ -z $(ls -A "$TMPDIR" | grep '^pre-push') && $(<.local/toolchains/fixture) == installed ]]
echo 'Pre-push fixtures passed'

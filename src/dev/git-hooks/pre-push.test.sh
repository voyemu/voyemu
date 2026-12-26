#!/usr/bin/env bash
# Exercise the Git protocol with a small stand-in for the full compiler pass.
set -euo pipefail
hooks=$(cd "$(dirname "$0")" && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/voyemu-pre-push-test.XXXXXXXX")
trap 'rm -rf -- "${work:?}"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=test@example.invalid
export GIT_COMMITTER_NAME=$GIT_AUTHOR_NAME GIT_COMMITTER_EMAIL=$GIT_AUTHOR_EMAIL
remote="$work/remote"
git init -q --bare "$remote"
git init -q "$work/local repo"
cd "$work/local repo"
mkdir -p src/app
cat > src/app/errorprone.cmake <<'CMAKE'
cmake_minimum_required(VERSION 3.22)
execute_process(COMMAND git ls-files --cached --others --exclude-standard -- *.java
    OUTPUT_VARIABLE files COMMAND_ERROR_IS_FATAL ANY OUTPUT_STRIP_TRAILING_WHITESPACE)
file(READ .local/toolchains/fixture tool)
if(NOT files STREQUAL "Good.java" OR NOT tool STREQUAL "installed")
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
good=$(git rev-parse HEAD)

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
    [[ -z $(ls -A .local/build/jobs) ]]
}
reject 'install the pinned' HEAD:refs/heads/missing
mkdir -p .local/toolchains
printf installed > .local/toolchains/fixture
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
cp .git/index "$work/index"
git tag -am Duplicate duplicate
push +HEAD:refs/heads/existing refs/tags/duplicate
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
[[ -z $(ls -A .local/build/jobs) && $(<.local/toolchains/fixture) == installed ]]
echo 'Pre-push fixtures passed'

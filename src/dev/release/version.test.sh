#!/bin/bash
# Runs version.sh on copies of the files it edits: a beta and a stable release set the version, the
# date and the README links and pass CheckReleaseVersion; an undated or mismatched changelog heading
# and a stable release whose README still calls it a prerelease fail without changing a file.
# Usage: version.test.sh JAVA
set -euo pipefail
java=${1:?java required}
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
script="$project/src/dev/release/version.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/release-version-test.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
fail() {
    echo "FAIL: $*" >&2
    exit 1
}
files=(src/app/CMakeLists.txt README.md README.ru.md CHANGELOG.md CHANGELOG.ru.md)
# Copies the edited files of the project to a new tree $1 and gives both changelogs the heading $2.
tree() {
    local root=$1 heading=$2 file
    for file in "${files[@]}"; do
        mkdir -p "$root/$(dirname "$file")"
        cp "$project/$file" "$root/$file"
    done
    for file in CHANGELOG.md CHANGELOG.ru.md; do
        sed -i "0,/^## .*/s//$heading/" "$root/$file"
    done
}
tree "$work/beta" "## 9.8.7-beta6 — 2031-02-03"
[[ "$("$script" 9.8.7-beta6 "$work/beta")" == 2031-02-03 ]] || fail "beta date"
grep -qx 'set(VOYEMU_VERSION "9.8.7-beta6")' "$work/beta/src/app/CMakeLists.txt" || fail "beta version"
grep -qx 'set(VOYEMU_RELEASE_DATE "2031-02-03")' "$work/beta/src/app/CMakeLists.txt" || fail "beta release date"
for readme in README.md README.ru.md; do
    grep -qF '[Voyemu 9.8.7-beta6](https://github.com/voyemu/voyemu/releases/tag/v9.8.7-beta6)' "$work/beta/$readme" ||
        fail "release link of $readme"
    [[ "$(diff "$project/$readme" "$work/beta/$readme" | grep -c '^[<>]')" == 2 ]] || fail "one changed line of $readme"
done
"$java" "$project/src/dev/checks/CheckReleaseVersion.java" "$work/beta" > /dev/null || fail "beta check"
# A second run changes nothing.
cp -a "$work/beta" "$work/beta-again"
"$script" 9.8.7-beta6 "$work/beta-again" > /dev/null
diff -r "$work/beta" "$work/beta-again" > /dev/null || fail "second run"

tree "$work/stable" "## 9.8.7 — 2031-02-04"
if "$script" 9.8.7 "$work/stable" 2> /dev/null; then
    fail "stable release with prerelease README text"
fi
sed -i -E 's/ is a prerelease with archives/ has archives/; s/ — предварительный релиз с архивами/ содержит архивы/' \
    "$work/stable/README.md" "$work/stable/README.ru.md"
"$script" 9.8.7 "$work/stable" > /dev/null || fail "stable release"
"$java" "$project/src/dev/checks/CheckReleaseVersion.java" "$work/stable" > /dev/null || fail "stable check"

for heading in "## 9.8.7-beta6" "## 9.8.7-beta5 — 2031-02-03" "## 9.8.7-beta6 - 2031-02-03"; do
    tree "$work/bad" "$heading"
    cp -a "$work/bad" "$work/bad-before"
    if "$script" 9.8.7-beta6 "$work/bad" 2> /dev/null; then
        fail "heading $heading"
    fi
    diff -r "$work/bad-before" "$work/bad" > /dev/null || fail "changed files after heading $heading"
    rm -rf "$work/bad" "$work/bad-before"
done
tree "$work/dates" "## 9.8.7-beta6 — 2031-02-03"
sed -i 's/^## 9.8.7-beta6 — 2031-02-03$/## 9.8.7-beta6 — 2031-02-04/' "$work/dates/CHANGELOG.ru.md"
if "$script" 9.8.7-beta6 "$work/dates" 2> /dev/null; then
    fail "different changelog dates"
fi
if "$script" 9.8.7_beta6 "$work/beta" 2> /dev/null; then
    fail "malformed version"
fi
echo "version.sh test passed"

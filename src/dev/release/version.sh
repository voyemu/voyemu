#!/bin/bash
# Sets the release VERSION in the tree at ROOT from its changelogs: both must start with the heading
# "## VERSION — YYYY-MM-DD". Writes VERSION and the date to VOYEMU_VERSION and VOYEMU_RELEASE_DATE of
# src/app/CMakeLists.txt and the release link of the Install section of README.md and README.ru.md.
# Prints the date.
# Usage: version.sh VERSION ROOT
set -euo pipefail
version=${1:?version required}
root=${2:?root required}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$ ]] || { echo "Invalid version $version" >&2; exit 1; }
date=
for changelog in CHANGELOG.md CHANGELOG.ru.md; do
    heading=$(grep -m1 '^## ' "$root/$changelog" || true)
    if [[ ! "$heading" =~ ^"## $version — "([0-9]{4}-[0-9]{2}-[0-9]{2})$ ]]; then
        echo "$changelog must start with \"## $version — YYYY-MM-DD\", not \"$heading\"" >&2
        exit 1
    fi
    [[ -z "$date" || "$date" == "${BASH_REMATCH[1]}" ]] || { echo "The changelogs date $version differently" >&2; exit 1; }
    date=${BASH_REMATCH[1]}
done
# Replaces the one line of FILE that matches PATTERN by the sed expression EXPRESSION.
replace() {
    local file=$1 pattern=$2 expression=$3
    [[ "$(grep -c -E "$pattern" "$root/$file")" == 1 ]] || { echo "Expected one line of $file to match $pattern" >&2; exit 1; }
    sed -i -E "/$pattern/$expression" "$root/$file"
}
link='\[Voyemu [^]]*\]\(https:\/\/github\.com\/voyemu\/voyemu\/releases\/tag\/v[^)]*\)'
# The Install text calls a prerelease so; a stable release needs its own wording first.
for readme in README.md README.ru.md; do
    if [[ "$version" != *-* ]] && grep -E "$link" "$root/$readme" | grep -q -i -E 'prerelease|предварительн'; then
        echo "$readme calls the release a prerelease; reword its Install section for $version" >&2
        exit 1
    fi
done
replace src/app/CMakeLists.txt '^set\(VOYEMU_VERSION "' "s/\"[^\"]*\"/\"$version\"/"
replace src/app/CMakeLists.txt '^set\(VOYEMU_RELEASE_DATE "' "s/\"[^\"]*\"/\"$date\"/"
for readme in README.md README.ru.md; do
    replace "$readme" "$link" "s/$link/[Voyemu $version](https:\/\/github.com\/voyemu\/voyemu\/releases\/tag\/v$version)/"
done
echo "$date"

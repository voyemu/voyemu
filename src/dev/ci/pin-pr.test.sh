#!/bin/bash
set -euo pipefail
# Runs the real pin pull request script against a local product repository and a recording gh.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
script="$project/src/dev/ci/pin-pr.sh"
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/pin-pr.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
tag=e2fs-helpers-0123abcd
base="https://github.com/voyemu/voyemu-deps/releases/download/$tag"
mkdir -p "$work/bin" "$work/tag/src/app"
cat > "$work/bin/gh" << 'EOF'
#!/bin/bash
printf '%s\n' "$*" >> "$GH_LOG"
EOF
chmod +x "$work/bin/gh"
export PATH="$work/bin:$PATH" GH_LOG="$work/gh.log"
manifest() {
    printf '{\n    "schema": 1,\n    "e2fsprogs": {\n        "helpers": {\n            "linux-x64": {\n                "a9": {\n                    "url": "%s",\n                    "sha256": "%s"\n                }\n            }\n        }\n    },\n    "other": [\n        1\n    ]\n}\n' "$1" "$2"
}
manifest "$base/a9-linux-x64" bbbb > "$work/tag/src/app/toolchain.json"
git init -q --bare "$work/origin.git"
git init -q -b main "$work/product"
mkdir -p "$work/product/src/app"
manifest "https://github.com/voyemu/voyemu-deps/releases/download/e2fs-helpers-old/a9-linux-x64" aaaa > "$work/product/src/app/toolchain.json"
git -C "$work/product" add -A
git -C "$work/product" -c user.name=t -c user.email=t@example.invalid commit -q -m base
git -C "$work/product" remote add origin "$work/origin.git"
cd "$work/tag"
bash "$script" "$work/product" "$tag" .e2fsprogs.helpers
cmp <(manifest "$base/a9-linux-x64" bbbb) <(git -C "$work/origin.git" show "pins/$tag:src/app/toolchain.json")
[[ "$(git -C "$work/origin.git" log -1 --format=%s "pins/$tag")" == "Pin $tag" ]]
grep -q "^pr create --repo voyemu/voyemu --base main --head pins/$tag --title Pin $tag" "$work/gh.log"
echo "PASS pull request with the release pins"
# A product that already pins the release opens nothing.
git -C "$work/product" checkout -q main
git -C "$work/product" merge -q --ff-only "pins/$tag"
: > "$work/gh.log"
bash "$script" "$work/product" "$tag" .e2fsprogs.helpers | grep -q "already pins"
[[ ! -s "$work/gh.log" ]]
echo "PASS no change"
# A pin outside the release is refused.
manifest "https://example.invalid/a9" cccc > "$work/tag/src/app/toolchain.json"
if bash "$script" "$work/product" "$tag" .e2fsprogs.helpers > refused.log 2>&1; then
    echo "FAIL accepted a pin outside the release" >&2
    exit 1
fi
grep -q "outside the release" refused.log
echo "PASS foreign URL"

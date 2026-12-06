#!/bin/bash
set -euo pipefail
# Runs the real mirror publish script against a double of gh that keeps the releases of one repository
# in a directory: each release is a directory with id, and each asset a JSON record with its file.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/mirror-publish.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/releases" "$work/out"
cat > "$work/bin/gh" << 'EOF'
#!/bin/bash
# gh double: release view|create|upload and api of release ids, asset lists and asset deletion.
set -euo pipefail
state=$GH_STATE
echo "$*" >> "$state/calls.log"
tag_dir() { echo "$state/releases/$1"; }
case "$1 $2" in
    "release view")
        [[ -d "$(tag_dir "$3")" ]]
        ;;
    "release create")
        mkdir "$(tag_dir "$3")"
        echo $((RANDOM + 1000)) > "$(tag_dir "$3")/id"
        ;;
    "release upload")
        tag=$3
        shift 5
        [[ "${1:-}" != --clobber ]] || shift
        for file in "$@"; do
            name=$(basename "$file")
            # A planned failure answers like GitHub without storing the asset.
            if [[ -f "$state/fail-$name" ]]; then
                rm "$state/fail-$name"
                echo "HTTP 404: Not Found" >&2
                exit 1
            fi
            jq -n --arg name "$name" --argjson size "$(stat -c %s "$file")" \
                --arg digest "sha256:$(sha256sum "$file" | cut -d' ' -f1)" --argjson id "$RANDOM" \
                '{id: $id, name: $name, state: "uploaded", size: $size, digest: $digest}' > "$(tag_dir "$tag")/$name.json"
        done
        ;;
    "api repos/"*)
        path=${2#repos/*/*/}
        query=$4
        if [[ "$path" == releases/tags/* ]]; then
            cat "$(tag_dir "${path#releases/tags/}")/id"
        fi
        ;;
    "api --paginate")
        id=$(echo "$3" | sed -E 's|.*/releases/([0-9]+)/assets.*|\1|')
        dir=$(grep -lx "$id" "$state"/releases/*/id | xargs dirname)
        shopt -s nullglob
        records=("$dir"/*.json)
        jq -s . "${records[@]}" < /dev/null | jq -r "$5"
        ;;
    "api -X")
        id=${4##*/}
        rm "$(grep -l "\"id\": $id," "$state"/releases/*/*.json)"
        ;;
    *)
        echo "Unexpected gh $*" >&2
        exit 1
        ;;
esac
EOF
chmod +x "$work/bin/gh"
export GH_STATE="$work" PATH="$work/bin:$PATH" MIRROR_UPLOAD_PAUSE=0 MIRROR_RETRY_PAUSE=0
script="$project/src/dev/mirror/publish.sh"
sha() { printf '%s' "$1" | sha256sum | cut -d' ' -f1; }
one="$(sha one)-one.h"
two="$(sha two)-two.h"
printf one > "$work/out/$one"
printf two > "$work/out/$two"
echo '{}' > "$work/out/mirror.json"
echo notice > "$work/out/NOTICE.md"
echo text > "$work/out/LICENSE-MIT.txt"
touch "$work/fail-$two"
bash "$script" voyemu/deps "$work/out" > "$work/first.log" 2>&1
[[ -f "$work/releases/mirror-${one:0:1}/$one.json" && -f "$work/releases/mirror-${two:0:1}/$two.json" ]]
echo "PASS each asset in the release of its first digit, a failed upload retried"
[[ -f "$work/releases/mirror/mirror.json.json" && -f "$work/releases/mirror/LICENSE-MIT.txt.json" ]]
echo "PASS index published last"
: > "$work/calls.log"
bash "$script" voyemu/deps "$work/out" > "$work/second.log" 2>&1
grep -q "Uploaded 0 assets" "$work/second.log"
! grep -q "release upload mirror-" "$work/calls.log"
echo "PASS published assets kept"
record="$work/releases/mirror-${one:0:1}/$one.json"
jq '.state = "starter"' "$record" > "$work/record" && mv "$work/record" "$record"
bash "$script" voyemu/deps "$work/out" > "$work/broken.log" 2>&1
grep -q "Deleting the incomplete asset $one" "$work/broken.log" && grep -q "Uploaded 1 assets" "$work/broken.log"
[[ "$(jq -r .state "$record")" == uploaded ]]
echo "PASS incomplete asset deleted and uploaded again"
jq '.size = 1' "$record" > "$work/record" && mv "$work/record" "$record"
if bash "$script" voyemu/deps "$work/out" > "$work/differs.log" 2>&1; then
    echo "FAIL accepted a published asset that differs" >&2
    exit 1
fi
grep -q "Published $one differs" "$work/differs.log"
echo "PASS published asset that differs refused"

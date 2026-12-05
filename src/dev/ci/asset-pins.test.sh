#!/bin/bash
set -euo pipefail
# Runs asset-pins.sh on a fixture checkout with a nested pin section, a section that is a pin itself
# and an extra file.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/asset-pins.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
script="$project/src/dev/ci/asset-pins.sh"
mkdir -p "$work/src/app" "$work/src/dev/ci" "$work/build"
cat > "$work/src/dev/ci/assets.json" << 'EOF'
{"schema": 1, "inputs": [], "outputs": [], "kinds": {
    "helpers": {"pins": [["tools", "helpers"]], "extra": ["NOTICE"], "inputs": []},
    "single": {"pins": [["single"]], "inputs": []}
}}
EOF
releases=https://github.com/voyemu/voyemu-deps/releases/download
cat > "$work/src/app/toolchain.json" << EOF
{
    "schema": 1,
    "tools": {
        "version": "1.0",
        "helpers": {
            "linux": {"a": {"url": "$releases/helpers-00000000/a-linux", "sha256": "$(printf 'old a' | sha256sum | cut -d' ' -f1)"}},
            "win32": {"a": {"url": "$releases/helpers-00000000/a-win32.exe", "sha256": "$(printf 'win a' | sha256sum | cut -d' ' -f1)"}}
        }
    },
    "single": {"url": "$releases/single-00000000/single.zip", "sha256": "$(printf 'zip' | sha256sum | cut -d' ' -f1)", "schemaField": 1}
}
EOF
jq --indent 4 . "$work/src/app/toolchain.json" > "$work/formatted" && mv "$work/formatted" "$work/src/app/toolchain.json"
printf 'new a' > "$work/build/a-linux"
printf 'win a' > "$work/build/a-win32.exe"
printf 'notice' > "$work/build/NOTICE"
(cd "$work/build" && sha256sum a-linux a-win32.exe NOTICE > SHA256SUMS)
mkdir -p "$work/single"
printf 'zip' > "$work/single/single.zip"
(cd "$work/single" && sha256sum single.zip > SHA256SUMS)
cd "$work"
bash "$script" check single single > /dev/null
echo "PASS equal bytes match their pins"
status=0
bash "$script" check helpers build > check.log || status=$?
[[ "$status" == 1 ]] && grep -q "a-linux" check.log && ! grep -q "a-win32" check.log
echo "PASS changed bytes differ from their pins"
bash "$script" write helpers build helpers-12345678 > /dev/null
[[ "$(jq -r '.tools.helpers.linux.a.url' src/app/toolchain.json)" == "$releases/helpers-12345678/a-linux" ]]
[[ "$(jq -r '.tools.helpers.linux.a.sha256' src/app/toolchain.json)" == "$(printf 'new a' | sha256sum | cut -d' ' -f1)" ]]
[[ "$(jq -r '.tools.helpers.win32.a.url' src/app/toolchain.json)" == "$releases/helpers-12345678/a-win32.exe" ]]
[[ "$(jq -r '.tools.version' src/app/toolchain.json)" == 1.0 && "$(jq -r '.single.schemaField' src/app/toolchain.json)" == 1 ]]
bash "$script" check helpers build > /dev/null
echo "PASS pins set to the release and the built bytes"
bash "$script" write single single single-87654321 > /dev/null
[[ "$(jq -r '.single.url' src/app/toolchain.json)" == "$releases/single-87654321/single.zip" ]]
jq --indent 4 . src/app/toolchain.json | cmp - src/app/toolchain.json
echo "PASS a section that is a pin itself keeps its fields and the file format"
printf 'new' > build/b-linux
(cd build && sha256sum a-linux a-win32.exe NOTICE b-linux > SHA256SUMS)
status=0
bash "$script" check helpers build 2> missing.log || status=$?
[[ "$status" == 2 ]] && grep -q "built file b-linux has no pin" missing.log
echo "PASS a built file without a pin is refused"
rm build/a-win32.exe
(cd build && sha256sum a-linux NOTICE b-linux > SHA256SUMS)
status=0
bash "$script" write helpers build helpers-1 2> absent.log || status=$?
[[ "$status" == 2 ]] && grep -q "names a-win32.exe, which the build did not produce" absent.log
echo "PASS a pin without a built file is refused"

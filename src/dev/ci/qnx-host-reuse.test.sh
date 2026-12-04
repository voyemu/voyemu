#!/bin/bash
set -euo pipefail
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
mkdir -p "$project/.local/build/jobs"
work=$(mktemp -d "$project/.local/build/jobs/qnx-host-reuse.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
git init -q
git config user.name Fixture
git config user.email fixture@example.invalid
mkdir -p src/app mock artifact
# Writes the engine pin of toolchain.json and the Windows runtime identity of qnx-host.json.
write_catalog() {
    printf '{"schema":1,"qnxEngines":{"windows_file_backend":%s},"tools":%s}\n' \
        "$1" "${TOOLS:-1}" > src/app/toolchain.json
    printf '{"recipe":1,"windows_file_backend":{"verified_runtime":{"files":{"lib.dll":{"bytes":%s}%s},"qnx_file_backend":{%s}}}}\n' \
        "$2" "$3" "$4" > src/app/qnx-host.json
}
write_catalog null 42 '' ''
echo recipe > src/app/build-cmd
git add src/app && git commit -qm producer
export PRODUCER=$(git rev-parse HEAD)
export ARTIFACT="$work/artifact" GITHUB_OUTPUT="$work/output" TMPDIR="$work"
asset=qnx-host-windows-x64.zip
printf 'verified engine fixture\n' > "$ARTIFACT/$asset"
pin=$(shasum -a 256 "$ARTIFACT/$asset" | cut -d' ' -f1)
write_build_receipt() {
    printf '{"schema":%s,"sha256":"%s","asset":"%s","commit":"%s"}\n' \
        "$1" "$pin" "$asset" "$PRODUCER" > "$ARTIFACT/build.json"
}
write_verification_receipt() {
    printf '{"schema":1,"sha256":"%s","host":"windows-x64","commit":"%s","reproducible":%s}\n' \
        "$pin" "$PRODUCER" "$1" > "$ARTIFACT/verification.json"
}
write_build_receipt 1
write_verification_receipt true
build_pin="{\"sha256\":\"$pin\"}"
engine_file=",\"qemu-system-aarch64.exe\":{\"sha256\":\"$pin\",\"bytes\":42}"
engine_pin="\"engine_sha256\":\"$pin\""
write_catalog "$build_pin" 42 "$engine_file" "$engine_pin"
git commit -qam pin
release=$(git rev-parse HEAD)

export FIXTURE_GIT=$(command -v git)
export EXPECTED_ASSET=$asset
cat > mock/git <<'MOCK'
#!/bin/bash
set -euo pipefail
if [[ "$1" == fetch ]]; then
    [[ "$*" == "fetch --no-tags --depth=1 https://github.com/voyemu/voyemu.git $PRODUCER" ]]
else
    exec "$FIXTURE_GIT" "$@"
fi
MOCK
cat > mock/gh <<'MOCK'
#!/bin/bash
set -euo pipefail
case "$*" in
    'api repos/voyemu/voyemu/actions/runs/123')
        printf '{"conclusion":"%s","event":"workflow_dispatch","head_repository":{"full_name":"voyemu/voyemu"},"path":".github/workflows/qnx-host.yml","head_sha":"%s"}\n' \
            "${RESULT:-success}" "$PRODUCER"
        ;;
    'api --paginate --slurp repos/voyemu/voyemu/actions/runs/123/artifacts?per_page=100')
        printf '[{"artifacts":[{"name":"qnx-host-windows-x64","expired":%s},{"name":"qnx-host-windows-x64-asset","expired":false},{"name":"qnx-host-windows-x64-repeat","expired":false}]},{"artifacts":[{"name":"qnx-host-windows-x64-01234567","expired":%s}]}]\n' \
            "${EXPIRED:-false}" "${TAGGED_EXPIRED:-true}"
        ;;
    'run download 123 --repo voyemu/voyemu --name qnx-host-windows-x64 --dir out' | \
    'run download 123 --repo voyemu/voyemu --name qnx-host-windows-x64-01234567 --dir out')
        mkdir out
        cp "$ARTIFACT/$EXPECTED_ASSET" "$ARTIFACT/build.json" "$ARTIFACT/verification.json" out/
        ;;
    *) echo "Unexpected gh request $*" >&2; exit 1 ;;
esac
MOCK
cat > mock/sha256sum <<'MOCK'
#!/bin/bash
exec shasum -a 256 "$@"
MOCK
chmod +x mock/*
for tool in cmake cp dirname mkdir mktemp rm shasum; do
    ln -s "$(command -v "$tool")" "$work/mock/$tool"
done

run() {
    : > "$GITHUB_OUTPUT"
    PATH="$work/mock" /bin/bash "$project/src/dev/ci/qnx-host-reuse.sh" 123 windows-x64 "$asset" "$pin" "$1" out voyemu/voyemu
}
reject() {
    if run "$1" > rejected.log 2>&1; then
        echo "Successfully reused an invalid artifact" >&2
        exit 1
    fi
    test ! -s "$GITHUB_OUTPUT"
}
run "$release"
grep -qx 'reused=true' "$GITHUB_OUTPUT"
cmp "out/$asset" "$ARTIFACT/$asset"
rm -r out
EXPIRED=true run "$release"
grep -qx 'reused=false' "$GITHUB_OUTPUT"
test ! -e out
EXPIRED=true TAGGED_EXPIRED=false run "$release"
grep -qx 'reused=true' "$GITHUB_OUTPUT"
rm -r out
TAGGED_EXPIRED=false reject "$release"
test ! -e out
RESULT=failure reject "$release"
test ! -e out
write_catalog "$build_pin" 43 "$engine_file" "$engine_pin"
git commit -qam disallowed-catalog-drift
reject HEAD
test ! -e out
TOOLS=2 write_catalog "$build_pin" 42 "$engine_file" "$engine_pin"
git commit -qam disallowed-toolchain-drift
reject HEAD
test ! -e out
write_build_receipt '"1"'
reject "$release"
rm -r out
write_build_receipt 1
write_verification_receipt '"true"'
reject "$release"
rm -r out
write_verification_receipt true
echo changed > src/app/build-cmd
git commit -qam source-change
reject HEAD
test ! -e out
echo tampered >> "$ARTIFACT/$asset"
reject "$release"
echo 'QNX checked archive reuse and fallback fixtures passed'

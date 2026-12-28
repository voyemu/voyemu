#!/bin/bash
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${VOYEMU_SUPERVISOR_TEST_TMPDIR:-$root/.local/work/tmp}
mkdir -p "$work"
tmp=$(mktemp -d "$work/qnx-preload-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
sed -n '/^VOYEMU_STARTUP_EXTENSION=/,/^qm_sc() {/p' "${1:-$root/src/guest/qnx/persistent-runtime.sh}" | sed '$d' > "$tmp/stage.sh"
# Redirect only the guest hook path; every other statement is the production excerpt.
sed "s|/log/startup-extension.sh|$tmp/hook.sh|g" "$tmp/stage.sh" > "$tmp/source.sh"
function /bin/ls { [ "$LD_PRELOAD" = /proc/boot/bin/Snapdragon.rgb ] && return "$implant_rc"; }
check_ambient() {
    /bin/bash -c '[ "${LD_PRELOAD+x}" = "$1" ] && [ "${LD_PRELOAD-}" = "$2" ]' preload-child "$ancestor_present" "$ancestor" || { echo "child preload leaked ($mode/$hook)"; exit 1; }
    [ "${LD_PRELOAD+x}" = "$ancestor_present" ] && [ "${LD_PRELOAD-}" = "$ancestor" ] || { echo "ambient preload leaked ($mode/$hook)"; exit 1; }
}
for mode in unset empty inherited; do
    for hook in append empty unset; do
        case $hook in
            append) echo 'export LD_PRELOAD="${LD_PRELOAD:+$LD_PRELOAD:}extension-a:extension-b"' ;;
            empty) echo 'export LD_PRELOAD=' ;;
            unset) echo 'unset LD_PRELOAD' ;;
        esac > "$tmp/hook.sh"
        (
            ancestor= ancestor_present=
            case $mode in
                unset) unset LD_PRELOAD ;;
                empty) export LD_PRELOAD=; ancestor_present=x ;;
                inherited) ancestor='user-a:user-b'; ancestor_present=x; export LD_PRELOAD="$ancestor" ;;
            esac
            implant_rc=0
            . "$tmp/source.sh"
            check_ambient
            expected=
            if [ "$hook" = append ]; then expected="${ancestor:+$ancestor:}extension-a:extension-b"; fi
            [ "$qm_extension_preload" = "$expected" ]
            [ "$qm_render_preload" = "${expected:+$expected:}/proc/boot/bin/Snapdragon.rgb" ]
            [ "$qm_observer_preload" = "${expected:+$expected:}/proc/boot/bin/qditest" ]
            LD_PRELOAD="$qm_render_preload" /bin/bash -c '[ "$LD_PRELOAD" = "$1" ]' renderer-child "$qm_render_preload"
            LD_PRELOAD="$qm_observer_preload" /bin/bash -c '[ "$LD_PRELOAD" = "$1" ]' observer-child "$qm_observer_preload"
            function renderer { [ "$LD_PRELOAD" = "$qm_render_preload" ] || return 99; return 17; }
            function observer { [ "$LD_PRELOAD" = "$qm_observer_preload" ]; }
            # Implant failures must remain observable to the caller.
            rc=0; LD_PRELOAD="$qm_render_preload" renderer || rc=$?
            [ "$rc" -eq 17 ]
            LD_PRELOAD="$qm_observer_preload" observer
            check_ambient
        )
    done
done
echo 'return 0' > "$tmp/hook.sh"
rc=0; (implant_rc=23; . "$tmp/source.sh"; exit 99) || rc=$?
[ "$rc" -eq 1 ]
echo 'return 24' > "$tmp/hook.sh"
rc=0; (implant_rc=0; . "$tmp/source.sh"; exit 99) || rc=$?
[ "$rc" -eq 1 ]
echo 'persistent preload isolation: 9 environment cases and failure gates passed'

# Exercise the storage bridge in a private fixture. The guest itself owns the initialization marker.
runtime=${1:-$root/src/guest/qnx/persistent-runtime.sh}
sed -n '/^qm_bind_oem_update() {/,/^}/p' "$runtime" |
    sed -e "s|/var/update|$tmp/userdata/oem-update|g" -e "s| /update| $tmp/update|g" > "$tmp/update.sh"
[[ -s "$tmp/update.sh" ]] || { echo 'missing persistent OEM update bridge'; exit 1; }
. "$tmp/update.sh"
mkdir "$tmp/userdata"
qm_bounded() {
    local tag=$1 executable=$2
    shift 2
    case "$executable" in
        /bin/mkdir) [ "$update_fault" != mkdir ] && /bin/mkdir "$@" ;;
        /bin/ln) [ "$tag" = userdata-update-link ] && [ "$update_fault" != link ] &&
            [ "$1" = -sP ] && /bin/ln -s "$2" "$3" ;;
        *) return 99 ;;
    esac
}
update_fault=mkdir
if qm_bind_oem_update; then exit 1; fi
[ ! -e "$tmp/update" ]
update_fault=link
if qm_bind_oem_update; then exit 1; fi
[ ! -e "$tmp/update" ]
update_fault=none
qm_bind_oem_update
[ ! -e "$tmp/update/.qfilerecord" ]
printf oem > "$tmp/update/.qfilerecord"
rm "$tmp/update"
qm_bind_oem_update
[ "$(cat "$tmp/update/.qfilerecord")" = oem ]
rm "$tmp/update"
mkdir "$tmp/update"
if qm_bind_oem_update; then exit 1; fi
[ -d "$tmp/update" ] && [ ! -L "$tmp/update" ]
rmdir "$tmp/update"
ln -s "$tmp/unavailable" "$tmp/update"
if qm_bind_oem_update; then exit 1; fi
[ "$(readlink "$tmp/update")" = "$tmp/unavailable" ]
echo 'OEM update bridge: fresh, restart, namespace collision and failure gates passed'

sed -n '/^qm_setting_state() {/,/^qm_owner_pid() {/p' "$runtime" | sed -e '$d' -e "s|/bin/grep|$(command -v grep)|g" > "$tmp/readiness.sh"
[ -s "$tmp/readiness.sh" ] || { echo 'missing native settings readiness'; exit 1; }
. "$tmp/readiness.sh"
refuse() {
    if "$@"; then echo "unexpected readiness: $*"; return 1; fi
}
marker="$tmp/settings-initialized"
nv="$tmp/native-settings"
[ "$(qm_setting_state "$marker" "$nv")" = fresh ]
printf 1234567890 > "$nv"
refuse qm_setting_state "$marker" "$nv"
: > "$marker"
[ "$(qm_setting_state "$marker" "$nv")" = saved ]
printf invalid > "$nv"
refuse qm_setting_state "$marker" "$nv"
rm "$nv"
refuse qm_setting_state "$marker" "$nv"
rm "$marker"
ln -s "$tmp/missing" "$marker"
refuse qm_setting_state "$marker" "$nv"
rm "$marker"

(
    rm -f "$tmp/ready" "$tmp/service.log"
    sleep 8 &
    target=$!
    trap 'kill "$target" 2>/dev/null || :; wait "$target" 2>/dev/null || :' EXIT
    printf 'QIP SETTING OEM-LOADED pid=%s\n' "$target" > "$tmp/service.log"
    qm_ready "$target" .30 "$tmp/service.log" saved "$tmp/ready" "$marker"
    refuse qm_ready "$target" .12 "$tmp/service.log" fresh "$tmp/ready" "$marker"
    printf '%s\n' "$target" > "$tmp/ready"
    : > "$marker"
    refuse qm_ready "$target" .12 "$tmp/service.log" pid "$tmp/ready" "$marker"
    printf '%s' "$target" > "$tmp/ready"
    qm_ready "$target" .30 "$tmp/service.log" fresh "$tmp/ready" "$marker"
    qm_ready "$target" .30 "$tmp/service.log" pid "$tmp/ready" "$marker"
    refuse qm_ready "$target" .12 "$tmp/service.log" other "$tmp/ready" "$marker"
    echo FATAL: >> "$tmp/service.log"
    refuse qm_ready "$target" .12 "$tmp/service.log" pid "$tmp/ready" "$marker"
    : > "$tmp/service.log"
    refuse qm_ready "$target" .12 "$tmp/service.log" saved "$tmp/ready" "$marker"
    kill "$target"
    wait "$target" || :
    refuse qm_ready "$target" .12 "$tmp/service.log" fresh "$tmp/ready" "$marker"
)
echo 'OEM startup gates: saved callback, true fresh, invalid storage, PID ownership and failures passed'

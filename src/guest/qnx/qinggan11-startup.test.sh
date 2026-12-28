#!/bin/bash
# Runs the Free A11 cold startup that preparation produced ($1) against service stubs: the
# settings, HMI and theme manager gates, the OEM graphics environment and argv, and the units
# that the OEM boot list enables.
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${VOYEMU_SUPERVISOR_TEST_TMPDIR:-$root/.local/work/tmp}
mkdir -p "$work"
tmp=$(mktemp -d "$work/qnx-free-startup.XXXXXX")
stop_services() {
    if [ -f "$tmp/pids" ]; then kill $(cat "$tmp/pids") 2>/dev/null || :; fi
    rm -f "$tmp/pids"
}
cleanup() {
    stop_services
    wait 2>/dev/null || :
    rm -rf "$tmp"
}
trap cleanup EXIT
runtime=$1
# Guest paths move into the fixture; the deadline of each gate shrinks to one second.
localize() {
    sed -e "s|/proc/boot/usr/bin/wc|wc|g;s|/proc/boot/bin/grep|grep|g;s|/proc/boot/bin/cat|cat|g" \
        -e "s|/bin/sleep|sleep|g;s|LD_PRELOAD=[^ ]* ||g;s|/usr/bin/|$tmp/bin/|g;s|/log/|$tmp/log/|g" \
        -e "s|/update/|$tmp/update/|g;s|/var/|$tmp/var/|g;s|/etc/clsboot/|$tmp/etc/|g" \
        -e 's/\(qm_ready "$qm_[a-z]*"\) 30 /\1 1 /'
}
printf '%s\n' "$runtime" | sed -n '/^qm_setting_state() {$/,/^)$/p' | localize > "$tmp/gates.sh"
printf '%s\n' "$runtime" | sed -n '/^qm_units=/p' | localize > "$tmp/units.sh"
printf '%s\n' "$runtime" | sed -n '/^for qm_file in \/log\/run\/setting.pid /,/^# Stream the real Screen composition/p' |
    sed '$d' | localize > "$tmp/cold.sh"
for part in gates units cold; do
    [ -s "$tmp/$part.sh" ] || { echo "missing $part of the Free startup"; exit 1; }
done
grep -q 'qm_ready "$qm_setting" 1 ' "$tmp/cold.sh"
grep -q 'qm_ready "$qm_hmi" 1 ' "$tmp/cold.sh"
grep -q 'qm_ready "$qm_theme" 1 ' "$tmp/cold.sh"
mkdir -p "$tmp/bin" "$tmp/etc"
# A service stub records its start and, by its mode file, the readiness it reports.
cat > "$tmp/service" <<'SH'
#!/bin/bash
name=${0##*/}
dir=${0%/bin/*}
echo "$$" >> "$dir/pids"
printf '%s\n' "$@" > "$dir/$name.argv"
printf '%s\n' "${XDG_RUNTIME_DIR-}" "${TMPDIR-}" > "$dir/$name.env"
for gate in setting hmimgr themmgr; do
    [ -s "$dir/log/run/$gate.pid" ] && echo "$gate" >> "$dir/$name.ready"
done
echo "$name" >> "$dir/order"
mode=$(cat "$dir/mode.$name" 2>/dev/null || echo silent)
case $mode in
    pid) printf '%s' "$$" > "$dir/log/run/$name.pid" ;;
    fresh) : > "$dir/update/.qfilerecord"; printf '%s' "$$" > "$dir/log/run/$name.pid" ;;
    saved) printf '%s' "$$" > "$dir/log/run/$name.pid"; echo "QIP SETTING OEM-LOADED pid=$$" >&2 ;;
    fatal) echo 'FATAL: stub' >&2 ;;
esac
exec sleep 30
SH
chmod +x "$tmp/service"
for name in setting powermgr themmgr ivcd hmimgr themebg animation point light gauge; do
    ln "$tmp/service" "$tmp/bin/$name"
done
qm_bounded() { shift; "$@"; }
qm_export_screen() { :; }
. "$tmp/gates.sh"
reset() {
    stop_services
    rm -rf "$tmp/log" "$tmp/update" "$tmp/var" "$tmp"/order "$tmp"/*.argv "$tmp"/*.env "$tmp"/*.ready "$tmp"/mode.*
    mkdir -p "$tmp/log/run" "$tmp/update" "$tmp/var/voyemu-mcu"
    for name in setting hmimgr themmgr; do echo pid > "$tmp/mode.$name"; done
}
cold() {
    # The guest shell runs without nounset and without errexit: unset service PIDs of other
    # stages stay empty and a lookup that finds nothing is not an exit. bash 3.2 also applies
    # errexit inside a sourced file even in a condition, so the harness turns it off.
    # Its ksh accepts `wait ""` as a no-op while bash 3.2 rejects it: the builtin gets that one
    # behaviour of the guest shell here and keeps the rest.
    (
        set +u +e
        wait() { [ "$#" = 1 ] && [ -z "$1" ] && return 0; builtin wait "$@"; }
        . "$tmp/units.sh"; . "$tmp/cold.sh"
    ) > "$tmp/cold.log" 2>&1
}
started() { grep -qx "$1" "$tmp/order" 2>/dev/null; }
# The graphics units start in the background; wait until the last one recorded its start.
settle() {
    for _ in $(seq 50); do started gauge && return; sleep .1; done
    echo 'gauge never started'; cat "$tmp/cold.log"; exit 1
}
# The OEM boot list of 6.11.1 and 7.3.1: no theme background, the welcome animation.
printf '%s\n' '# if need disable unit' 12_light 13_point 14_gauge '#15_themebg' 16_animation 17_alarmaudioapp > "$tmp/etc/unboot.list"
for mode in fresh saved; do
    reset
    echo "$mode" > "$tmp/mode.setting"
    if [ "$mode" = saved ]; then
        : > "$tmp/update/.qfilerecord"
        printf 0123456789 > "$tmp/var/voyemu-mcu/settings.bin"
    fi
    cold || { cat "$tmp/cold.log"; echo "$mode cold startup failed"; exit 1; }
    settle
    grep -q "QIP SETTING READY mode=$mode " "$tmp/cold.log"
    # The OEM order: settings service ready, then the managers, then the graphics units.
    [ "$(sed -n 1p "$tmp/order")" = setting ]
    for name in powermgr themmgr hmimgr; do started "$name"; done
    ! started themebg
    for name in animation point light gauge; do
        started "$name"
        [ "$(cat "$tmp/$name.ready")" = "$(printf '%s\n' setting hmimgr themmgr)" ] ||
            { echo "$name started before the OEM services were ready"; exit 1; }
        printf '%s\n' "-config=/usr/share/theme/application_$name.cfg" | cmp - "$tmp/$name.argv"
        printf '%s\n' /run/user/0 /data | cmp - "$tmp/$name.env"
    done
done
# A boot list with the theme background starts it too, with the OEM environment.
reset
echo fresh > "$tmp/mode.setting"
printf '%s\n' 15_themebg 16_animation > "$tmp/etc/unboot.list"
cold || { cat "$tmp/cold.log"; exit 1; }
settle
started themebg && started animation
printf '%s\n' /run/user/0 /data | cmp - "$tmp/themebg.env"
printf '%s\n' '#15_themebg' '#16_animation' > "$tmp/etc/unboot.list"
reset
echo fresh > "$tmp/mode.setting"
cold || { cat "$tmp/cold.log"; exit 1; }
settle
! started themebg && ! started animation && started gauge
echo 'Free cold startup: OEM order, readiness gates, environment, argv and boot list PASS'
# No graphics unit starts when a gate fails.
printf '%s\n' 16_animation > "$tmp/etc/unboot.list"
for failure in setting-silent setting-fatal hmimgr-silent themmgr-silent saved-without-page stale-pid; do
    reset
    echo fresh > "$tmp/mode.setting"
    case $failure in
        setting-silent) echo silent > "$tmp/mode.setting" ;;
        setting-fatal) echo fatal > "$tmp/mode.setting" ;;
        hmimgr-silent) echo silent > "$tmp/mode.hmimgr" ;;
        themmgr-silent) echo silent > "$tmp/mode.themmgr" ;;
        saved-without-page) : > "$tmp/update/.qfilerecord" ;;
        stale-pid) printf 12345 > "$tmp/log/run/hmimgr.pid" ;;
    esac
    if cold; then echo "cold startup passed with $failure"; exit 1; fi
    sleep .2
    for name in themebg animation point light gauge; do
        ! started "$name" || { echo "$name started with $failure"; exit 1; }
    done
done
echo 'Free cold startup: no graphics unit after a failed settings, HMI or theme gate PASS'

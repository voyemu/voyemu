#!/bin/bash
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
qnx_runtime=${2:-$root/src/guest/qnx/qnx-runtime.sh}
work=${VOYEMU_SUPERVISOR_TEST_TMPDIR:-$root/.local/build/tmp}
mkdir -p "$work"
tmp=$(mktemp -d "$work/qnx-owner-restart.XXXXXX")
cleanup() {
 for job in $(jobs -pr); do kill "$job" 2>/dev/null || :; done
 wait
 rm -rf "$tmp"
}
trap cleanup EXIT
stage=${1:-$root/src/guest/qnx/persistent-runtime.sh}
# Original ivcd default TCP mode listens on 80; dummy selects 6456.
# Execute the extracted launch argv against a stub, without starting a guest.
ivcd() { [ "$#" -eq 0 ]; }
ivcd_launch=$(sed -n '/^\/usr\/bin\/ivcd /{s@/usr/bin/ivcd@ivcd@;s@ 2>.*@@;p;}' "$qnx_runtime")
[ -n "$ivcd_launch" ]
eval "$ivcd_launch"
sed -n '/^qm_owner_pid() {/,/^}/p' "$stage" |
 sed "s|/log/run|$tmp|g" > "$tmp/owner.sh"
[ -s "$tmp/owner.sh" ]
. "$tmp/owner.sh"
if [ "$#" -eq 3 ]; then
 # Execute the cold startup commands produced by the real preparation function.
 printf '%s\n' "$3" | sed -n '/^qm_background=\$!$/,/^if ! qm_wait_window /p' |
  sed '1d;$d' |
  sed "s|/usr/bin/sysmgrtool|fixture_sysmgr|g;s|/usr/bin/|$tmp/|g;s|/log/run/|$tmp/|g" > "$tmp/cold.sh"
 [ -s "$tmp/cold.sh" ]
 mkfifo "$tmp/hold"
 cat > "$tmp/owner" <<'SH'
#!/bin/sh
set -eu
printf '%s\n' "$@" > "$0.argv"
printf '%s\n' "${QGFX_CLUSTER_UI:-0}" "${XDG_RUNTIME_DIR-}" "${TMPDIR-}" > "$0.env"
printf '%s\n' "$$" > "$0.pid"
read -r line < "${0%/*}/hold"
SH
 chmod +x "$tmp/owner"
 for owner in point light gauge; do ln "$tmp/owner" "$tmp/$owner"; done
 # The stage composes this preload before the owners start; the stubs ignore it.
 qm_render_preload=
 qm_export_screen() { :; }
 qm_bounded() { shift; "$@"; }
 # The stock sysmgr appends restart to owners with m_restart_par enabled.
 for owner in point light gauge; do
  printf '    <action_exec>\n      <m_args nums="2"><arg>/usr/bin/%s</arg><arg>-config=/usr/share/theme/application_%s.cfg</arg></m_args>\n      <m_restart_par>1</m_restart_par>\n    </action_exec>\n' "$owner" "$owner"
 done > "$tmp/boot_cfg.xml"
 fixture_sysmgr() {
  local action=$1 name=$2 args
  case $action in
   start)
    args=$(awk -v owner="/usr/bin/$name" '
     index($0, "<arg>" owner "</arg>") { selected=1 }
     /<\/action_exec>/ { selected=0 }
     selected && /<m_restart_par>1<\/m_restart_par>/ { print "restart" }
    ' "$tmp/boot_cfg.xml")
    "$tmp/$name" "-config=/usr/share/theme/application_$name.cfg" ${args:+"$args"} &
    ;;
   stop)
    kill "$(cat "$tmp/$name.pid")"
    rm "$tmp/$name.pid"
    ;;
  esac
 }
 . "$tmp/cold.sh"
 for owner in point light gauge; do
  initial_pid=$(qm_owner_pid "$owner")
  printf '%s\n' "-config=/usr/share/theme/application_$owner.cfg" > "$tmp/expected-argv"
  if ! cmp -s "$tmp/expected-argv" "$tmp/$owner.argv"; then
   echo "$owner first launch must use the OEM initial argv"
   diff -u "$tmp/expected-argv" "$tmp/$owner.argv"; exit 1
  fi
  ui=0
  if [ "$owner" = gauge ]; then ui=1; fi
  printf '%s\n' "$ui" /run/user/0 /data > "$tmp/expected-env"
  cmp "$tmp/expected-env" "$tmp/$owner.env"
  fixture_sysmgr stop "$owner"
  wait "$initial_pid" 2>/dev/null || :
  fixture_sysmgr start "$owner"
  [ "$(qm_owner_pid "$owner")" != "$initial_pid" ]
  echo restart >> "$tmp/expected-argv"
  cmp "$tmp/expected-argv" "$tmp/$owner.argv"
 done
 # Execute the real post-export owner cleanup against the same supervisor fixture.
 printf '%s\n' "$3" | sed -n '/^echo "QC1 SCREENSHOT exit=/,/^for qm_service in /p' |
  sed '1d;$d' |
  sed "s|/usr/bin/sysmgrtool|fixture_sysmgr|g" > "$tmp/cold-stop.sh"
 [ -s "$tmp/cold-stop.sh" ]
 . "$tmp/cold-stop.sh"
 for owner in point light gauge; do [ ! -e "$tmp/$owner.pid" ]; done
 wait
 rm "$tmp/"{point,light,gauge}.argv
 printf '%s\n' 12345 > "$tmp/light.pid"
 if ( . "$tmp/cold.sh" ); then echo 'Cold start accepted a stale owner record'; exit 1; fi
 for owner in point light gauge; do [ ! -e "$tmp/$owner.argv" ]; done
 rm "$tmp/light.pid"
 echo 'A9 cold owners: OEM initial argv, environment, stale PID and OEM relaunch argv PASS'
fi
function /bin/sleep {
 [ "$1" = 0.1 ]
 if [ "$mode" = delayed ]; then printf '%s\n' "$pid" > "$tmp/$owner.pid"; fi
}
function kill {
 [ "$#" -eq 2 ] && [ "$1" = -0 ] && [ "$2" = "$pid" ] && [ "$mode" != dead ]
}
pid=1245224
mode=ready
for owner in point light gauge; do
 pid=$((pid+1))
 printf '%s\n' "$pid" > "$tmp/$owner.pid"
 [ "$(qm_owner_pid "$owner")" = "$pid" ]
done
owner=light
for mode in delayed missing malformed dead; do
 rm -f "$tmp/$owner.pid"
 case "$mode" in
  malformed) printf '%s\n' 01 > "$tmp/$owner.pid";;
  dead) printf '%s\n' "$pid" > "$tmp/$owner.pid";;
 esac
 case "$mode" in
  delayed)
   admitted=$(qm_owner_pid "$owner") || :
   if [ "$admitted" != "$pid" ]; then echo "delayed owner admitted '$admitted', expected $pid"; exit 1; fi
   ;;
  *) if qm_owner_pid "$owner" > /dev/null 2>&1; then echo "admitted $mode owner"; exit 1; fi;;
 esac
done
echo 'A9 cold owner start: verified PID and bounded failure PASS'

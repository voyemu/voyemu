#!/bin/bash
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
script=${1:-$root/src/guest/qnx/persistent-runtime.sh}
# A second argument cluster-ui expects the script to request the Kanzi observer of Gauge.
cluster_ui=${2-}
case $cluster_ui in ''|cluster-ui) ;; *) echo "usage: $0 [SCRIPT [cluster-ui]]"; exit 2;; esac
work=${VOYEMU_SUPERVISOR_TEST_TMPDIR:-$root/.local/work/tmp}
mkdir -p "$work"
tmp=$(mktemp -d "$work/qnx-supervisor.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
# The supervisor stage of the script, from its carrier helper to the end of its admission.
awk '/^qm_sc\(\) \{/{copy=1} copy{print} copy&&/^esac$/{exit}' "$script" |
 sed "s|/log/clsboot|$tmp/owned|g;s|/etc/clsboot|$tmp/etc|g;s|/bin/ls|qm_carrier|g;s|/usr/bin/clusterboot|qm_clusterboot|g" > "$tmp/setup.sh"
[ -s "$tmp/setup.sh" ]
qm_render_preload='extension-a:extension-b:/proc/boot/bin/Snapdragon.rgb'
LD_LIBRARY_PATH='/lib64:/proc/boot/lib64:/proc/boot/lib64/dll:/lib:/usr/lib'
echo '<generated factory config/>' > "$tmp/original.xml"
echo '<installed config/>' > "$tmp/installed.xml"
cat > "$tmp/driver.sh" <<'DRIVER'
set -eu
owned_path() { case "$1" in "$FIXTURE_DIR"/*) ;; *) exit 125;; esac; }
qm_ensure_calls=0
# Stands in for the guest module of the front library: it records the mode and the inputs that the
# script hands over, and the owners mode marks the generated config as rewritten in place.
qm_carrier() {
 [ "${LD_PRELOAD-}" = /proc/boot/bin/Snapdragon.rgb ] || return 125
 [ "$#" -eq 0 ] || return 125
 case ${VOYEMU_SUPERVISOR_CONFIG-} in
 abort)
  echo abort >> "$FIXTURE_DIR/calls"
  [ ! -L "$FIXTURE_DIR/etc/boot_cfg.xml" ] || rm "$FIXTURE_DIR/etc/boot_cfg.xml"
  return 0;;
 owners)
  echo owners >> "$FIXTURE_DIR/calls"
  [ "${VOYEMU_SUPERVISOR_PRELOAD-}" = "$EXPECTED_PRELOAD" ] || return 125
  [ "${LD_LIBRARY_PATH-}" = "$EXPECTED_LIBRARY" ] || return 125
  [ "${VOYEMU_SUPERVISOR_CLUSTER_UI-}" = "$EXPECTED_CLUSTER_UI" ] || return 125
  case $CASE in transform-failed) return 1;; owners-failed) return 125;; esac
  cmp -s "$FIXTURE_DIR/original.xml" "$FIXTURE_DIR/owned/boot_cfg.xml" || return 1
  echo '<owners installed/>' >> "$FIXTURE_DIR/owned/boot_cfg.xml"
  return 0;;
 ensure) ;;
 *) return 125;;
 esac
 [ -z "${VOYEMU_SUPERVISOR_PRELOAD+x}${VOYEMU_SUPERVISOR_CLUSTER_UI+x}" ] || return 125
 echo ensure >> "$FIXTURE_DIR/calls"
 qm_ensure_calls=$((qm_ensure_calls+1))
 if [ "$qm_ensure_calls" -eq 1 ]; then
  case $CASE in
  failed) return 1;; timeout|prepare-failed) return 125;;
  preserved|replay) return 0;;
  migrated) ;;
  *)
   [ ! -e "$FIXTURE_DIR/etc/boot_cfg.xml" ] && [ ! -L "$FIXTURE_DIR/etc/boot_cfg.xml" ] || return 125
   [ ! -e "$FIXTURE_DIR/owned/boot_cfg.xml" ] && [ ! -L "$FIXTURE_DIR/owned/boot_cfg.xml" ] || return 125
   mkdir -p "$FIXTURE_DIR/owned" || return 125
   ln -s "$FIXTURE_DIR/owned/boot_cfg.xml" "$FIXTURE_DIR/etc/boot_cfg.xml" || return 125
   return 2;;
  esac
 elif [ "$CASE" = migration-failed ]; then return 125
 fi
 [ -L "$FIXTURE_DIR/etc/boot_cfg.xml" ] || return 125
 cp "$FIXTURE_DIR/etc/boot_cfg.xml" "$FIXTURE_DIR/etc/migrated.xml" || return 125
 mv "$FIXTURE_DIR/etc/migrated.xml" "$FIXTURE_DIR/etc/boot_cfg.xml"
}
qm_clusterboot() {
 echo clusterboot >> "$FIXTURE_DIR/calls"
 [ "$#" -eq 2 ] && [ "$1" = -b ] && [ "$2" = gen ] || return 125
 cat "$FIXTURE_DIR/original.xml" > "$FIXTURE_DIR/etc/boot_cfg.xml"
 case $CASE in
 generator-zero) return 0;; generator-failed) return 2;; generator-timeout) return 125;;
 esac
 return 1
}
qm_bounded() { shift; "$@"; }
# Guest startup does not use errexit; every admission error must terminate explicitly.
set +e
. "$FIXTURE_DIR/setup.sh"
echo services >> "$FIXTURE_DIR/calls"
DRIVER
run_case() {
 local scenario=$1 expected=$2 expected_rc=$3 rc=0
 : > "$tmp/calls"
 FIXTURE_DIR="$tmp" CASE="$scenario" EXPECTED_PRELOAD="$qm_render_preload" EXPECTED_LIBRARY="$LD_LIBRARY_PATH" \
  EXPECTED_CLUSTER_UI="${cluster_ui:+1}" qm_render_preload="$qm_render_preload" LD_LIBRARY_PATH="$LD_LIBRARY_PATH" \
  /bin/bash "$tmp/driver.sh" > "$tmp/driver.log" 2>&1 || rc=$?
 printf '%s\n' $expected > "$tmp/expected-calls"
 if { [ "$expected_rc" = success ] && [ "$rc" -ne 0 ]; } || { [ "$expected_rc" = failure ] && [ "$rc" -eq 0 ]; } || ! cmp -s "$tmp/expected-calls" "$tmp/calls"; then
  echo "supervisor $scenario: expected $expected_rc with $expected; got rc=$rc"
  cat "$tmp/calls" "$tmp/driver.log"
  exit 1
 fi
}
for scenario in preserved migrated factory failed timeout prepare-failed generator-zero generator-failed generator-timeout transform-failed owners-failed migration-failed; do
 rm -rf "$tmp/etc" "$tmp/owned"
 mkdir -p "$tmp/etc" "$tmp/owned"
 case $scenario in
 preserved|failed|timeout) cp "$tmp/installed.xml" "$tmp/etc/boot_cfg.xml";;
 migrated) cp "$tmp/installed.xml" "$tmp/owned/boot_cfg.xml"; ln -s "$tmp/owned/boot_cfg.xml" "$tmp/etc/boot_cfg.xml";;
 esac
 case $scenario in
 preserved|migrated)
  run_case "$scenario" 'ensure services' success
  [ ! -L "$tmp/etc/boot_cfg.xml" ]
  cmp "$tmp/installed.xml" "$tmp/etc/boot_cfg.xml";;
 factory)
  run_case "$scenario" 'ensure clusterboot owners ensure services' success
  [ ! -L "$tmp/etc/boot_cfg.xml" ]
  { cat "$tmp/original.xml"; echo '<owners installed/>'; } > "$tmp/expected-factory.xml"
  cmp "$tmp/expected-factory.xml" "$tmp/etc/boot_cfg.xml"
  printf '<!-- retained installed extension and transaction state -->\n' >> "$tmp/etc/boot_cfg.xml"
  cp "$tmp/etc/boot_cfg.xml" "$tmp/replay.xml"
  run_case replay 'ensure services' success
  cmp "$tmp/replay.xml" "$tmp/etc/boot_cfg.xml";;
 failed|timeout)
  run_case "$scenario" 'ensure abort' failure
  cmp "$tmp/installed.xml" "$tmp/etc/boot_cfg.xml";;
 prepare-failed)
  run_case "$scenario" 'ensure abort' failure
  [ ! -e "$tmp/etc/boot_cfg.xml" ] && [ ! -L "$tmp/etc/boot_cfg.xml" ];;
 generator-zero|generator-failed|generator-timeout)
  run_case "$scenario" 'ensure clusterboot abort' failure;;
 transform-failed|owners-failed)
  run_case "$scenario" 'ensure clusterboot owners abort' failure;;
 migration-failed)
  run_case "$scenario" 'ensure clusterboot owners ensure abort' failure;;
 esac
 [ ! -L "$tmp/etc/boot_cfg.xml" ] || { echo "temporary prefix retained after $scenario"; exit 1; }
done
echo "A9 persistent supervisor: preserved/migrated byte identity, native factory/replay and fail-closed admission PASS${cluster_ui:+ with the Kanzi Gauge switch}"

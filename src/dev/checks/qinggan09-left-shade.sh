#!/usr/bin/env bash
# Run from the project root with an independently prepared qinggan09 test machine
# and the development JDK on PATH or selected through JAVA_HOME.
set -euo pipefail

if [[ $# != 2 || ( $2 != home && $2 != setting ) ]]; then
    echo "Usage: bash src/dev/checks/qinggan09-left-shade.sh TEST_MACHINE_PATH home|setting" >&2
    exit 2
fi

launcher=com.qinggan.app.launcher
setting=com.qinggan.app.setting
machine=$(cd -- "$1" && pwd -P)
context=$2
java_dir=
if [[ -n ${JAVA_HOME:-} ]]; then java_dir=$JAVA_HOME/bin/; fi
if ! command -v "${java_dir}java" >/dev/null || ! command -v "${java_dir}javac" >/dev/null; then
    echo "Supply the development JDK through JAVA_HOME or PATH" >&2
    exit 2
fi
umask 077
source "$(dirname "$0")/../scratch.sh"
json_classes=$(mktemp -d "$scratch/qinggan09-left-shade-json.XXXXXXXX")
trap 'rm -rf -- "$json_classes" || true' EXIT
"${java_dir}javac" -encoding UTF-8 -d "$json_classes" \
    src/prepare/java/com/voyemu/prepare/Json.java src/dev/checks/Qinggan09LeftShadeJson.java
shade_json() {
    "${java_dir}java" -cp "$json_classes" com.voyemu.prepare.Qinggan09LeftShadeJson "$@"
}
# The machine names its profile; the embedded profile.json declares qinggan09 on the 8155 board.
profile=$(shade_json profile "$machine/runtime.json")
if ! shade_json platform "$machine/profile.json"; then
    echo "Supply a qinggan09 test machine on the 8155 board" >&2
    exit 2
fi
case "${machine##*/}" in
    "$profile"|"$profile"-voboost*) echo "Supply a dedicated qinggan09 test machine" >&2; exit 2 ;;
esac

voyemu=${VOYEMU:-./voyemu}
artifacts=$(mktemp -d "$scratch/qinggan09-left-shade-$context.XXXXXXXX")
echo "Evidence: $artifacts"
session=null
request_number=0

api() {
    local operation=$1
    local fields=$2
    local response=$3
    request_number=$((request_number + 1))
    shade_json request "${artifacts##*/}-$request_number" "$operation" "$profile" "$session" "$fields" \
        | "$voyemu" test --request - > "$response" 2>> "$artifacts/voyemu.log"
    local status=$?
    (( status == 0 )) && shade_json ok "$response"
}

collect_guest_diagnostic() (
    local adb=".local/toolchains/native-sdk/platform-tools/adb"
    local socket="localfilesystem:$artifacts/drawer-$1.sock"
    local port boot seen
    [[ -x $adb && -s $artifacts/closed.json ]] || return 1
    port=$(shade_json guest-port "$artifacts/ready.json" "$session") || return 1
    boot=$(shade_json guest-boot "$artifacts/closed.json") || return 1
    export ADB_LOCAL_TRANSPORT_MAX_PORT=1 ADB_MDNS_AUTO_CONNECT=-
    trap '"$adb" -L "$socket" kill-server; rm -f -- "${socket#localfilesystem:}"' EXIT
    "$adb" -L "$socket" start-server >&2 || return 1
    "$adb" -L "$socket" connect "127.0.0.1:$port" >&2 || return 1
    seen=$("$adb" -L "$socket" -s "127.0.0.1:$port" shell -T cat /proc/sys/kernel/random/boot_id) || return 1
    [[ $seen == "$boot" ]] || return 1
    if [[ $1 == routing ]]; then
        "$adb" -L "$socket" -s "127.0.0.1:$port" shell -T dumpsys -t 5 input | awk '
            /RecentQueue:/ { tail_lines = 16 }
            tail_lines > 0 { print; --tail_lines; next }
            /VehicleHiboardDelegate|Viewport.*displayId|TouchStatesByDisplay/ && lines++ < 50 { print }
        ' || return 1
    else
        "$adb" -L "$socket" -s "127.0.0.1:$port" shell -T logcat -d -b main \
            VehicleHiBoardBarNew:I VehicleHiBoardBar:I InputDispatcher:W "*:S" | tail -n 2000 || return 1
    fi
    seen=$("$adb" -L "$socket" -s "127.0.0.1:$port" shell -T cat /proc/sys/kernel/random/boot_id) || return 1
    [[ $seen == "$boot" ]]
)

cleanup() {
    local status=$?
    local screenshot_fields
    trap - EXIT
    if [[ -n ${routing_pid:-} ]]; then wait "$routing_pid" || true; fi
    if [[ $session != null ]]; then
        if (( status != 0 )); then
            collect_guest_diagnostic log > "$artifacts/oem-drawer.log" 2> "$artifacts/oem-drawer-adb.log" || true
            # Screenshot output must be inside the installation, even with external scratch.
            if screenshot_fields=$(shade_json screenshot-fields "$(pwd -P)/.local/work/tmp/${artifacts##*/}/failure-screen"); then
                api session.screenshot "$screenshot_fields" "$artifacts/failure-screenshot.json" || true
            fi
            api session.ui '{"screen":"primary","timeout_ms":10000}' \
                "$artifacts/failure-ui.json" || true
        fi
        if ! api session.stop '{"timeout_ms":60000}' "$artifacts/stop.json" ||
            ! shade_json clean "$artifacts/stop.json"; then
            echo "Failed to stop the owned test session. See $artifacts/stop.json" >&2
            status=1
        fi
    fi
    rm -rf -- "$json_classes" || true
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

start_fields=$(shade_json start-fields "$machine")
api session.start "$start_fields" "$artifacts/start.json"
started_session=$(shade_json session "$artifacts/start.json")
session=$started_session
api session.wait '{"predicate":"android.ready","timeout_ms":60000}' "$artifacts/ready.json"
shade_json ready "$artifacts/ready.json"

observe() {
    api session.ui '{"screen":"primary","timeout_ms":5000}' "$1"
}

if [[ $context == setting ]]; then
    observe "$artifacts/before-launch.json"
    boot=$(shade_json boot "$artifacts/before-launch.json")
    launch_fields=$(shade_json launch-fields "$setting" "$boot")
    api multimedia.launch "$launch_fields" "$artifacts/launch.json"
    foreground=$setting
else
    foreground=$launcher
fi

select_ui() {
    shade_json select "$1" "$launcher" "$foreground" "$2"
}

wait_for_ui() {
    local stage=$1
    local deadline=$((SECONDS + 35))
    local attempt=0
    local observation
    if [[ $stage == open ]]; then deadline=$((SECONDS + 8)); fi
    while (( SECONDS < deadline )); do
        attempt=$((attempt + 1))
        observation="$artifacts/$stage-ui.json"
        if [[ $stage == open ]]; then observation="$artifacts/open-ui-$attempt.json"; fi
        if observe "$observation" &&
            select_ui "$stage" "$observation" > "$artifacts/$stage.json"; then
            if [[ $stage == open ]]; then cp "$observation" "$artifacts/open-ui.json"; fi
            return 0
        fi
        sleep 1
    done
    echo "Timed out waiting for $stage in $context" >&2
    return 1
}

wait_for_ui closed
gesture_fields=$(shade_json gesture-fields "$artifacts/closed.json")
api input.gesture "$gesture_fields" "$artifacts/gesture.json"
if [[ ${VOYEMU_SHADE_INPUT_TRACE:-0} == 1 ]]; then
    collect_guest_diagnostic routing > "$artifacts/input-routing.log" 2> "$artifacts/input-routing-adb.log" &
    routing_pid=$!
fi
shade_json gesture-ok "$artifacts/gesture.json"
wait_for_ui open
shade_json fresh "$artifacts/closed.json" "$artifacts/open.json" "$artifacts/gesture.json"
wait_for_ui reclosed
shade_json same-boot "$artifacts/open.json" "$artifacts/reclosed.json"
echo "PASS: OEM Drive Mode card is visible after opening the left shade from $context"

#!/bin/bash
set -euo pipefail
# Replay the diagnostic through the API and ADB doubles. No guest is started.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
source "$(dirname "$0")/../scratch.sh"
work=$(mktemp -d "$scratch/left-shade-replay.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
cd "$work"
export VOYEMU_WORK_DIR="$work/replay-workspace"
mkdir "$VOYEMU_WORK_DIR"
machine='test machine "8155"'
mkdir -p "$machine" src/dev/checks src/prepare/java/com/voyemu/prepare .local/toolchains/native-sdk/platform-tools
for file in src/dev/scratch.sh src/dev/checks/qinggan09-left-shade.sh src/dev/checks/Qinggan09LeftShadeJson.java \
    src/prepare/java/com/voyemu/prepare/Json.java; do
    ln -s "$project/$file" "$file"
done
printf '{"profile":"shade-fixture"}\n' > "$machine/runtime.json"
printf '{"platform":"qinggan09","board":"8155"}\n' > "$machine/profile.json"
cat > mock-voyemu <<'VOYEMU'
#!/bin/bash
set -euo pipefail
[[ "$*" == "test --request -" ]] || exit 90
printf 'test request\n' >> "$REPLAY/invocations"
IFS= read -r request
printf '%s\n' "$request" >> "$REPLAY/requests"
launcher=com.qinggan.app.launcher
foreground=$launcher
if [[ -f "$REPLAY/setting" ]]; then foreground=com.qinggan.app.setting; fi
case "$request" in
    *'"op":"session.start"'*)
        [[ "$request" == *'test machine \"8155\"","scenario":"fresh","timeout_ms":120000}' ]] || exit 91
        case "$REPLAY_MODE" in
            start-invalid) printf '{"ok":true,"result":{"session":{"id":"","ownership_id":"owner-fixture"}}}\n' ;;
            start-malformed) printf '{"ok":true}trailing\n' ;;
            *) printf '{"ok":true,"result":{"session":{"id":"session-fixture","ownership_id":"owner-fixture"}}}\n' ;;
        esac
        exit 0
        ;;
esac
[[ "$request" == *'"session":{"id":"session-fixture","ownership_id":"owner-fixture"}'* ]] || exit 92
case "$request" in
    *'"op":"session.wait"'*)
        id=session-fixture
        if [[ "$REPLAY_MODE" == foreign-owner ]]; then id=unowned; fi
        printf '{"ok":true,"result":{"ready":true,"last_observation":{"deliveries":{"android":{"owned_adb":{"owner":"%s","console_port":5554,"adbd_port":5555}}}}}}\n' "$id"
        ;;
    *'"op":"multimedia.launch"'*)
        [[ "$request" == *'"package":"com.qinggan.app.setting","boot_id":"boot-fixture","screen":"primary"}' ]] || exit 93
        : > "$REPLAY/setting"
        printf '{"ok":true}\n'
        ;;
    *'"op":"input.gesture"'*)
        [[ "$request" == *'"expected":{"boot_id":"boot-fixture","source_instance":"source-fixture"'* ]] || exit 94
        [[ "$request" == *'"window":{"id":"aa11bb2","type":2002,'* ]] || exit 99
        [[ "$request" == *'"points":[{"x":12,"y":300,"at_ms":0},'*'{"x":960,"y":300,"at_ms":300}]}' ]] || exit 95
        : > "$REPLAY/gesture"
        printf '{"ok":true,"result":{"pre_dispatch_fenced":true,"sdk_completed":true,"pointer_released":true,"sent":['
        for ((step=0; step<11; step++)); do
            if ((step)); then printf ','; fi
            printf '{"completed_monotonic_us":%s}' "$((10 + step))"
        done
        printf ']}}\n'
        ;;
    *'"op":"session.ui"'*)
        overlay_width=24
        current_focus=false
        start=9000
        end=11000
        revision=closed
        handle='{"x":0,"y":100,"width":24,"height":400}'
        nodes="{\"id\":\"handle\",\"parent\":null,\"window_id\":\"aa11bb2\",\"package\":\"$launcher\",\"resource_id\":\"$launcher:id/line_view\",\"class\":\"android.view.View\",\"visible\":true,\"enabled\":true,\"bounds\":$handle,\"clipped_bounds\":$handle}"
        if [[ -f "$REPLAY/gesture" && ! -f "$REPLAY/open" ]]; then
            : > "$REPLAY/open"
            overlay_width=1200
            current_focus=true
            start=22000
            if [[ "$REPLAY_MODE" == stale ]]; then start=19000; fi
            end=23000
            revision=open
            area='{"x":100,"y":100,"width":200,"height":150}'
            nodes="{\"id\":\"title\",\"parent\":\"card\",\"window_id\":\"aa11bb2\",\"package\":\"$launcher\",\"resource_id\":\"$launcher:id/tv_title\",\"visible\":true,\"text\":\"Electric\",\"clipped_bounds\":$area},
                {\"id\":\"card\",\"parent\":\"drawer\",\"window_id\":\"aa11bb2\",\"package\":\"$launcher\",\"resource_id\":\"$launcher:id/rl_root\",\"class\":\"android.widget.RelativeLayout\",\"visible\":true,\"enabled\":true,\"clickable\":true,\"bounds\":$area,\"clipped_bounds\":$area},
                {\"id\":\"drawer\",\"parent\":null,\"window_id\":\"aa11bb2\",\"package\":\"$launcher\",\"resource_id\":\"$launcher:id/screen_up_vehicle_hiboard_new\",\"visible\":true}"
        fi
        if [[ "$REPLAY_MODE" == ambiguous ]]; then nodes="$nodes,$nodes"; fi
        cat <<JSON
{"ok":true,"result":{"format":"voyemu.session.ui.v1","multimedia":[{"screen":"primary","complete":true,"status":"ok","width":1920,"height":720,"boot_id":"boot-fixture","source_instance":"source-fixture","revision":"$revision","host_interval":{"start_ns":"$start","end_ns":"$end"},"nodes":[$nodes],"windows":[{"id":"4ebc658","type":1,"package":"$foreground","bounds":{"x":0,"y":0,"width":1920,"height":720}},{"id":"aa11bb2","type":2002,"layer":4,"package":"$launcher","title":"drawer","read_complete":true,"current_focus":$current_focus,"bounds":{"x":0,"y":0,"width":$overlay_width,"height":720}}]}]}}
JSON
        ;;
    *'"op":"session.screenshot"'*)
        [[ "$request" == *'"artifact_dir":"'"$PWD/.local/work/tmp/qinggan09-left-shade-"*'/failure-screen","timeout_ms":10000}' ]] || exit 96
        printf '{"ok":true}\n'
        ;;
    *'"op":"session.stop"'*)
        [[ "$request" == *'"timeout_ms":60000}' ]] || exit 97
        if [[ "$REPLAY_MODE" == stop-unverified ]]; then
            printf '{"ok":true,"result":{"cleanup":{"verified":false}}}\n'
        else
            printf '{"ok":true,"result":{"cleanup":{"verified":true}}}\n'
        fi
        ;;
    *) exit 98 ;;
esac
VOYEMU
cat > .local/toolchains/native-sdk/platform-tools/adb <<'ADB'
#!/bin/bash
set -euo pipefail
[[ "$1" == -L && "$2" == localfilesystem:* ]] || exit 90
[[ "$ADB_LOCAL_TRANSPORT_MAX_PORT" == 1 && "$ADB_MDNS_AUTO_CONNECT" == - ]] || exit 91
shift 2
printf '%s\n' "$*" >> "$REPLAY/adb"
case "$1" in
    start-server|kill-server) ;;
    connect) [[ "$2" == '127.0.0.1:5555' ]] || exit 92 ;;
    -s)
        [[ "$2" == '127.0.0.1:5555' && "$3" == shell && "$4" == -T ]] || exit 93
        case "$5" in
            cat) printf 'boot-fixture\n' ;;
            dumpsys) printf 'RecentQueue:\nfixture route\n' ;;
            logcat) printf 'fixture OEM log\n' ;;
            *) exit 94 ;;
        esac
        ;;
    *) exit 95 ;;
esac
ADB
chmod +x mock-voyemu .local/toolchains/native-sdk/platform-tools/adb
export VOYEMU="$PWD/mock-voyemu" VOYEMU_SHADE_INPUT_TRACE=1 REPLAY REPLAY_MODE
replay() {
    REPLAY="$PWD/$1"
    REPLAY_MODE=$1
    mkdir "$REPLAY"
    bash src/dev/checks/qinggan09-left-shade.sh "$machine" "$2" > "$REPLAY/stdout" 2> "$REPLAY/stderr"
}
for context in home setting; do
    replay "$context" "$context"
    grep -Fx "PASS: OEM Drive Mode card is visible after opening the left shade from $context" "$REPLAY/stdout"
    evidence=$(sed -n 's/^Evidence: //p' "$REPLAY/stdout")
    grep -Fx 'fixture route' "$evidence/input-routing.log"
    test -s "$evidence/open.json"
    test -s "$evidence/reclosed.json"
    test -s "$evidence/stop.json"
done
replay foreign-owner home
test ! -e "$REPLAY/adb"
if replay stale home; then exit 1; fi
evidence=$(sed -n 's/^Evidence: //p' "$REPLAY/stdout")
test -s "$evidence/failure-screenshot.json"
test -s "$evidence/failure-ui.json"
test -s "$evidence/stop.json"
if replay stop-unverified home; then exit 1; else test "$?" = 1; fi
grep -F 'Failed to stop the owned test session' "$REPLAY/stderr"

for mode in start-invalid start-malformed; do
    if replay "$mode" home; then exit 1; else test "$?" = 1; fi
    cmp "$REPLAY/invocations" - <<'INVOCATIONS'
test request
INVOCATIONS
    test ! -e "$REPLAY/adb"
    evidence=$(sed -n 's/^Evidence: //p' "$REPLAY/stdout")
    test ! -e "$evidence/stop.json"
    printf 'PASS %s does not invoke an operation without an owned identity\n' "$mode"
done

# A matching title/card on an ambiguous tree must produce no observation.
REPLAY="$PWD/ambiguous"
REPLAY_MODE=ambiguous
mkdir "$REPLAY"
: > "$REPLAY/gesture"
printf '{"op":"session.ui","session":{"id":"session-fixture","ownership_id":"owner-fixture"}}\n' \
    | ./mock-voyemu test --request - > "$REPLAY/ui.json"
java_dir=
if [[ -n ${JAVA_HOME:-} ]]; then java_dir=$JAVA_HOME/bin/; fi
"${java_dir}javac" -encoding UTF-8 -d "$REPLAY" src/prepare/java/com/voyemu/prepare/Json.java \
    src/dev/checks/Qinggan09LeftShadeJson.java
owner=com.qinggan.app.launcher
if "${java_dir}java" -cp "$REPLAY" com.voyemu.prepare.Qinggan09LeftShadeJson \
    select open "$owner" "$owner" "$REPLAY/ui.json" > "$REPLAY/selected.json"; then
    exit 1
else
    test "$?" = 4
fi
test ! -s "$REPLAY/selected.json"
printf 'PASS ambiguous tree rejected\n'

# Replay variations of the attached-window witnesses directly to avoid UI polling timeouts.
evidence=$(sed -n 's/^Evidence: //p' "$PWD/home/stdout")
reject_observation() {
    if "${java_dir}java" -cp "$REPLAY" com.voyemu.prepare.Qinggan09LeftShadeJson \
        select "$1" "$owner" "$owner" "$REPLAY/$2.json" > "$REPLAY/selected.json"; then
        echo "Accepted $2" >&2
        exit 1
    else
        test "$?" = 4
    fi
    test ! -s "$REPLAY/selected.json"
    printf 'PASS rejected %s\n' "$2"
}
sed 's/"type":2002/"type":3/' "$evidence/closed-ui.json" > "$REPLAY/legacy-overlay.json"
reject_observation closed legacy-overlay
sed 's/"read_complete":true,//' "$evidence/closed-ui.json" > "$REPLAY/no-read-witness.json"
reject_observation closed no-read-witness
sed 's/"type":2002/"type":"2002"/' "$evidence/closed-ui.json" > "$REPLAY/string-overlay-type.json"
reject_observation closed string-overlay-type
sed 's/"current_focus":true/"current_focus":false,"active":true,"input_focused":true/' \
    "$evidence/open-ui.json" > "$REPLAY/legacy-focus.json"
reject_observation open legacy-focus

# A string viewport in an otherwise valid observation must not authorize a gesture.
sed 's/"width":1920/"width":"1920"/' "$evidence/closed-ui.json" > "$REPLAY/invalid-viewport.json"
if "${java_dir}java" -cp "$REPLAY" com.voyemu.prepare.Qinggan09LeftShadeJson \
    select closed "$owner" "$owner" "$REPLAY/invalid-viewport.json" > "$REPLAY/selected.json"; then
    echo 'Accepted a string viewport dimension' >&2
    exit 1
else
    test "$?" = 1
fi
test ! -s "$REPLAY/selected.json"
printf 'PASS string viewport dimension rejected\n'

printf '{"platform":"qinggan09","board":"8295"}\n' > "$machine/profile.json"
if replay wrong-board home; then exit 1; else test "$?" = 2; fi
test ! -e "$REPLAY/invocations"
printf 'PASS wrong board rejected before any API request\n'

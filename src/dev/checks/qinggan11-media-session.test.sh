#!/bin/bash
set -euo pipefail
# Replay the media session check through an API double. No guest is started.
project=$(cd "$(dirname "$0")/../../.." && pwd -P)
source "$(dirname "$0")/../scratch.sh"
work=$(mktemp -d "$scratch/media-session-replay.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
cd "$work"
export VOYEMU_WORK_DIR="$work/replay-workspace"
mkdir "$VOYEMU_WORK_DIR"
machine='test machine "8155"'
mkdir -p "$machine" src/dev/checks src/prepare/java/com/voyemu/prepare
for file in src/dev/scratch.sh src/dev/checks/qinggan11-media-session.sh src/dev/checks/Qinggan11MediaJson.java \
    src/prepare/java/com/voyemu/prepare/Json.java; do
    ln -s "$project/$file" "$file"
done
printf '{"profile":"media-fixture"}\n' > "$machine/runtime.json"
printf '{"platform":"qinggan11","board":"8155","features":{"usb_test_volume_visibility":true}}\n' \
    > "$machine/profile.json"
cat > mock-voyemu <<'VOYEMU'
#!/bin/bash
set -euo pipefail
[[ "$*" == "test --request -" ]] || exit 90
IFS= read -r request
printf '%s\n' "$request" >> "$REPLAY/requests"
state() { cat "$REPLAY/state" 2>/dev/null || echo home; }
node() {
    # node ID PARENT PACKAGE CLASS NAME X Y W H [EXTRA]
    printf '{"id":"%s","parent":%s,"package":"%s","class":"%s","resource_name":"%s","visible":true,"checked":false,"clipped_bounds":{"x":%s,"y":%s,"width":%s,"height":%s}%s}' \
        "$1" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$9" "${10:-}"
}
ui() {
    local package=$1 nodes=$2
    printf '{"ok":true,"result":{"multimedia":[{"screen":"primary","status":"ok","complete":true,"width":1920,"height":720,"boot_id":"boot-fixture","observation_id":"obs-%s","windows":[],"nodes":[%s]}]}}\n' \
        "$RANDOM" "$nodes"
}
case "$request" in
    *'"op":"session.start"'*)
        [[ "$request" == *'"scenario":"fresh"'* ]] || exit 91
        printf '{"ok":true,"result":{"session":{"id":"session-fixture","ownership_id":"owner-fixture"}}}\n'
        exit 0
        ;;
esac
[[ "$request" == *'"session":{"id":"session-fixture","ownership_id":"owner-fixture"}'* ]] || exit 92
case "$request" in
    *'"op":"session.wait"'*) printf '{"ok":true,"result":{"ready":true}}\n' ;;
    *'"op":"session.status"'*)
        mode=cold
        if [[ $REPLAY_MODE == warm ]]; then mode=restored; fi
        printf '{"ok":true,"result":{"deliveries":{"android":{"quickboot":{"mode":"%s"}}}}}\n' "$mode"
        ;;
    *'"op":"multimedia.usb.attach"'*) printf '{"ok":true,"result":{"attached":true}}\n' ;;
    *'"op":"multimedia.launch"'*)
        [[ "$request" == *'"boot_id":"boot-fixture","screen":"primary"'* ]] || exit 93
        case "$request" in
            *com.qinggan.app.video*) echo video-tab > "$REPLAY/state" ;;
            *com.qinggan.app.gallery*) echo gallery-list > "$REPLAY/state" ;;
            *com.qinggan.dvr*) echo dvr > "$REPLAY/state" ;;
        esac
        printf '{"ok":true}\n'
        ;;
    *'"op":"input.tap"'*)
        case "$(state)" in
            video-tab)
                [[ "$request" == *'"x":1500,"y":40'* ]] || exit 94
                echo video-list > "$REPLAY/state" ;;
            video-list)
                [[ "$request" == *'"x":250,"y":250'* ]] || exit 95
                echo 0 > "$REPLAY/position"
                echo video-playing > "$REPLAY/state" ;;
            gallery-list)
                [[ "$request" == *'"x":250,"y":250'* ]] || exit 96
                echo gallery-photo > "$REPLAY/state" ;;
            *) exit 97 ;;
        esac
        printf '{"ok":true}\n'
        ;;
    *'"op":"session.ui"'*)
        [[ "$request" == *'"screen":"primary"'* ]] || exit 98
        if [[ $REPLAY_MODE == rejected && $(state) == video-playing ]]; then
            printf '{"ok":true,"result":{"multimedia":[{"screen":"primary","status":"unavailable","error_code":"TREE_REJECTED","error":{"code":"TREE_REJECTED","message":"TREE_REJECTED: guest could not verify current UI tree; reason=viewserver_owner_conflict"}}]}}\n'
            exit 0
        fi
        v=com.qinggan.app.video g=com.qinggan.app.gallery
        case "$(state)" in
            home) ui launcher "" ;;
            video-tab) ui $v "$(node v1 null $v android.widget.RadioButton usb_radio1 1400 0 200 80)" ;;
            video-list)
                ui $v "$(node v1 null $v android.widget.RelativeLayout item_content_relview 100 100 300 300),$(node v2 null $v android.widget.RelativeLayout item_content_relview 500 100 300 300)" ;;
            video-playing)
                position=$(cat "$REPLAY/position")
                if [[ $REPLAY_MODE != stalled ]]; then echo $((position + 1000)) > "$REPLAY/position"; fi
                # Build JSON outside the nested substitution: Bash 3 can expand its braces.
                printf -v progress ',"progress":{"status":"available","indeterminate":false,"progress":%d}' "$position"
                ui $v "$(node v1 null $v android.view.SurfaceView "" 0 0 1920 720),$(node v2 null $v com.qinggan.app.commonlib.widget.video.VideoTimeBar timeBar 0 600 1920 20 "$progress")" ;;
            gallery-list)
                ui $g "$(node g1 null $g android.widget.ImageView "" 100 100 300 300 ',"image":{"drawable_status":"available","drawable_intrinsic_width":300}')" ;;
            gallery-photo)
                ui $g "$(node g1 null $g android.widget.ImageView photo 0 0 1920 720 ',"image":{"drawable_status":"available","drawable_intrinsic_width":1920}')" ;;
            dvr) ui com.qinggan.dvr "$(node d1 null com.qinggan.dvr android.view.TextureView "" 0 0 1920 720)" ;;
        esac
        ;;
    *'"op":"session.screenshot"'*)
        [[ "$request" == *'"artifact_dir":"'"$PWD/.local/work/tmp/qinggan11-media."*'/failure-screen"'* ]] || exit 96
        printf '{"ok":true}\n'
        ;;
    *'"op":"session.stop"'*) printf '{"ok":true,"result":{"cleanup":{"verified":true}}}\n' ;;
    *) exit 99 ;;
esac
VOYEMU
chmod +x mock-voyemu

run() {
    local mode=$1
    export REPLAY="$work/replay-$mode" REPLAY_MODE=$mode
    mkdir -p "$REPLAY"
    VOYEMU="$work/mock-voyemu" VOYEMU_MEDIA_INTERVAL=0 bash src/dev/checks/qinggan11-media-session.sh \
        "$machine" > "$REPLAY/out" 2> "$REPLAY/err"
}

run pass
grep -q '^PASS: ' "$REPLAY/out"
grep -q '"op":"session.stop"' "$REPLAY/requests"
for mode in rejected warm stalled; do
    if run "$mode"; then
        echo "The check passed in mode $mode" >&2
        exit 1
    fi
    grep -q '"op":"session.stop"' "$REPLAY/requests"
done
evidence=$(sed -n 's/^Evidence: //p' "$REPLAY/out")
test -s "$evidence/failure-screenshot.json"
grep -q 'TREE_REJECTED' "$work/replay-rejected/err"
grep -q 'did not start Android cold' "$work/replay-warm/err"
echo "Media session replay passed"

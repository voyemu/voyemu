#!/usr/bin/env bash
# Run from the project root with an independently prepared qinggan11 test machine whose profile
# has the usb_test_volume_visibility feature, and the development JDK on PATH or selected through
# JAVA_HOME. One cold session plugs in the USB drive and confirms through session.ui that the OEM
# Video plays a clip continuously, that the OEM Gallery shows a photo and that the OEM DVR shows the
# preview of the virtual rear camera.
set -euo pipefail

if [[ $# != 1 ]]; then
    echo "Usage: bash src/dev/checks/qinggan11-media-session.sh TEST_MACHINE_PATH" >&2
    exit 2
fi

machine=$(cd -- "$1" && pwd -P)
java_dir=
if [[ -n ${JAVA_HOME:-} ]]; then java_dir=$JAVA_HOME/bin/; fi
if ! command -v "${java_dir}java" >/dev/null || ! command -v "${java_dir}javac" >/dev/null; then
    echo "Supply the development JDK through JAVA_HOME or PATH" >&2
    exit 2
fi
umask 077
source "$(dirname "$0")/../scratch.sh"
json_classes=$(mktemp -d "$scratch/qinggan11-media-json.XXXXXXXX")
trap 'rm -rf -- "$json_classes" || true' EXIT
"${java_dir}javac" -encoding UTF-8 -d "$json_classes" \
    src/prepare/java/com/voyemu/prepare/Json.java src/dev/checks/Qinggan11MediaJson.java
media_json() {
    "${java_dir}java" -cp "$json_classes" com.voyemu.prepare.Qinggan11MediaJson "$@"
}
# The machine names its profile; the embedded profile.json selects the check by its properties.
profile=$(media_json profile "$machine/runtime.json")
if ! media_json platform "$machine/profile.json"; then
    echo "Supply a qinggan11 test machine whose profile has usb_test_volume_visibility" >&2
    exit 2
fi
case "${machine##*/}" in
    "$profile"|"$profile"-voboost*) echo "Supply a dedicated qinggan11 test machine" >&2; exit 2 ;;
esac

voyemu=${VOYEMU:-./voyemu}
interval=${VOYEMU_MEDIA_INTERVAL:-2}
artifacts=$(mktemp -d "$scratch/qinggan11-media.XXXXXXXX")
echo "Evidence: $artifacts"
session=null
request_number=0
ui_reads=0
ui_failures=0

api() {
    local operation=$1
    local fields=$2
    local response=$3
    request_number=$((request_number + 1))
    media_json request "${artifacts##*/}-$request_number" "$operation" "$profile" "$session" "$fields" \
        | "$voyemu" test --request - > "$response" 2>> "$artifacts/voyemu.log"
    local status=$?
    (( status == 0 )) && media_json ok "$response"
}

cleanup() {
    local status=$?
    trap - EXIT
    if [[ $session != null ]]; then
        if (( status != 0 )); then
            # Screenshot output must be inside the installation, even with external scratch.
            api session.screenshot "$(media_json screenshot-fields "$(pwd -P)/.local/work/tmp/${artifacts##*/}/failure-screen")" \
                "$artifacts/failure-screenshot.json" || true
        fi
        if ! api session.stop '{"timeout_ms":60000}' "$artifacts/stop.json" ||
            ! media_json clean "$artifacts/stop.json"; then
            echo "Failed to stop the owned test session. See $artifacts/stop.json" >&2
            status=1
        fi
    fi
    echo "session.ui reads: $ui_reads, failed: $ui_failures"
    rm -rf -- "$json_classes" || true
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

api session.start "$(media_json start-fields "$machine")" "$artifacts/start.json"
session=$(media_json session "$artifacts/start.json")
ready_deadline=$((SECONDS + 900))
until api session.wait '{"predicate":"android.ready","timeout_ms":60000}' "$artifacts/ready.json" &&
    media_json ready "$artifacts/ready.json"; do
    if (( SECONDS >= ready_deadline )); then
        echo "Android did not become ready" >&2
        exit 1
    fi
done
api session.status '{}' "$artifacts/status.json"
if ! media_json cold "$artifacts/status.json"; then
    echo "The session did not start Android cold; remove its checkpoint first" >&2
    exit 1
fi

# Every observation reads the primary screen; a failed read is evidence, never a pass. A rejected
# tree fails the check at once: the observer must confirm the state it reads.
observe() {
    local file=$1
    ui_reads=$((ui_reads + 1))
    api session.ui '{"screen":"primary","timeout_ms":15000}' "$file" || true
    local failure
    failure=$(media_json failure "$file") || return 0
    ui_failures=$((ui_failures + 1))
    echo "session.ui failed: $failure ($file)" >&2
    case "$failure" in
        TREE_REJECTED*|*cause=TREE_REJECTED*) exit 1 ;;
    esac
    return 1
}

# wait_for STAGE SECONDS: observes until the stage state is confirmed, tapping the navigation
# target that the helper names on the way.
wait_for() {
    local stage=$1
    local deadline=$((SECONDS + $2))
    local attempt=0
    local observation
    while (( SECONDS < deadline )); do
        attempt=$((attempt + 1))
        observation="$artifacts/$stage-$attempt.json"
        if observe "$observation"; then
            if media_json state "$stage" "$observation" > "$artifacts/$stage.json"; then
                cp "$observation" "$artifacts/$stage-ui.json"
                return 0
            fi
            if media_json tap "$stage" "$observation" > "$artifacts/$stage-tap-$attempt-fields.json"; then
                api input.tap "$(cat "$artifacts/$stage-tap-$attempt-fields.json")" \
                    "$artifacts/$stage-tap-$attempt.json" || true
            fi
        fi
        sleep "$interval"
    done
    echo "Timed out waiting for $stage" >&2
    return 1
}

launch() {
    local package=$1
    local observation="$artifacts/launch-$package.json"
    until observe "$observation"; do sleep "$interval"; done
    api multimedia.launch "$(media_json launch-fields "$package" "$(media_json boot "$observation")")" \
        "$artifacts/launch-$package-result.json"
}

api multimedia.usb.attach '{"timeout_ms":25000}' "$artifacts/usb.json"
media_json attached "$artifacts/usb.json"

launch com.qinggan.app.video
wait_for video-playing 240
# Continuous playback: the position advances in every later observation of the same clip.
media_json position "$artifacts/video-playing-ui.json" > "$artifacts/video-position-0"
for sample in 1 2 3; do
    sleep "$interval"
    until observe "$artifacts/video-sample-$sample.json"; do sleep "$interval"; done
    media_json position "$artifacts/video-sample-$sample.json" > "$artifacts/video-position-$sample"
    media_json advanced "$(cat "$artifacts/video-position-$((sample - 1))")" \
        "$(cat "$artifacts/video-position-$sample")"
done

launch com.qinggan.app.gallery
wait_for photo-shown 180

launch com.qinggan.dvr
wait_for dvr-preview 180

echo "PASS: USB video playback, photo display and DVR preview confirmed in one cold session"

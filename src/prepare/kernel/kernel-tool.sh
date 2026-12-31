#!/bin/bash
set -euo pipefail
# An exported CDPATH would make cd print its resolution next to pwd -P.
project="$(CDPATH= cd -P -- "$(dirname -- "$0")/../../.." && pwd -P)"
java=java
javac=javac
if [[ -n "${JAVA_HOME:-}" ]]; then
  java="$JAVA_HOME/bin/java"
  javac="$JAVA_HOME/bin/javac"
fi
source_dir="$project/src/prepare/java"
# Keep the kernel recipe self-contained within its declared source inputs.
scratch=${TMPDIR:-/tmp}
if [[ -n ${VOYEMU_WORK_DIR:-} ]]; then
  [[ -d $VOYEMU_WORK_DIR && $VOYEMU_WORK_DIR == /* && $VOYEMU_WORK_DIR != / &&
     ! $VOYEMU_WORK_DIR -ef $project && ! $VOYEMU_WORK_DIR -ef $project/.local/work &&
     ! -L $VOYEMU_WORK_DIR/tmp ]] || exit 1
  [[ $(cd -- "$VOYEMU_WORK_DIR" && pwd -P) == "$VOYEMU_WORK_DIR" ]] || exit 1
  scratch=$VOYEMU_WORK_DIR/tmp
fi
[[ $scratch == /* ]] || exit 1
mkdir -p "$scratch"
export TMPDIR="$scratch"
classes="$(mktemp -d "$scratch/can-kernel-java.XXXXXXXX")"
trap 'rm -rf "$classes"' EXIT
# KernelHostTools clears its subprocess environment and selects its cache from this root.
export VOYEMU_WORK_DIR="${VOYEMU_WORK_DIR:-$(cd "$classes" && pwd -P)}"
"$javac" -J-Djava.io.tmpdir="$classes" --release 25 -encoding UTF-8 -sourcepath "$source_dir" -d "$classes" \
  "$project/src/dev/toolchains/DownloadLock.java" "$project/src/prepare/kernel/"*.java
"$java" -Djava.io.tmpdir="$classes" -cp "$classes" com.voyemu.prepare.NativeCanKernel "$@"

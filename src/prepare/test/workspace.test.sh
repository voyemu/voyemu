#!/usr/bin/env bash
# Stop each real entry point at its first mktemp, before any installation, Git update or guest.
set -euo pipefail
src=$(cd "$(dirname "$0")/../.." && pwd -P)
workspace=$1
cd "$2"
export FIXTURE_ROOT="$PWD" SOURCE_DATE_EPOCH=0
mkdir bin
printf '%s\n' '#!/bin/bash' 'case "$1:$2" in rev-parse:--local-env-vars|diff:*) ;; rev-parse:*) echo "$FIXTURE_ROOT" ;; *) exit 1 ;; esac' > bin/git
printf '%s\n' '#!/bin/bash' '[[ $1 == -d && $TMPDIR == "$VOYEMU_WORK_DIR/tmp" && $2 == "$TMPDIR/"* ]] || exit 1' 'exit 91' > bin/mktemp
chmod +x bin/{git,mktemp}
export PATH="$PWD/bin:$PATH"
probe() {
    local status=0
    bash "$@" || status=$?
    if [[ $status != 91 ]]; then
        echo "Unexpected scratch selection in $1: status $status" >&2
        exit 1
    fi
}
probe "$src/dev/git-hooks/pre-commit"
printf 'refs/heads/example %040d refs/heads/example 0\n' 1 | probe "$src/dev/git-hooks/pre-push"
probe "$src/dev/release/archive.sh" 1.2.3 linux-x64 . output
probe "$src/dev/ci/qnx-host-sources.sh" macos-arm64 HEAD output
probe "$src/dev/checks/qinggan09-left-shade.sh" . home
probe "$src/dev/checks/qinggan11-media-session.sh" .
probe "$src/prepare/kernel/kernel-tool.sh"
probe "$src/prepare/test/api30-can-model-bridge/run.sh"
probe "$src/prepare/test/can-cold-boundary/run.sh"
for script in "$src/dev/"{checks/{qinggan09-left-shade,qinggan11-media-session},mirror/{fetch,publish},release/{archive,version},git-hooks/{pre-commit,pre-push},ci/{workflow-pin,toolchains-cache-key,toolchains-install,wine-install,qnx-host-sources}}.test.sh; do
    probe "$script" cmake .
done
# Use a synthetic checkout so even a broken guard cannot write into the real checkout.
mkdir -p src/dev src/prepare/kernel subdir
ln -s "$src/dev/scratch.sh" src/dev/scratch.sh
ln -s "$src/prepare/kernel/kernel-tool.sh" src/prepare/kernel/kernel-tool.sh
(
    cd subdir
    for invalid in relative "$workspace/../bad" "$FIXTURE_ROOT" "$FIXTURE_ROOT/.local/work" "${workspace%/*}/bad"; do
        if VOYEMU_WORK_DIR=$invalid bash -c 'source ../src/dev/scratch.sh'; then
            echo "Accepted invalid workspace: $invalid" >&2
            exit 1
        fi
    done
    [[ ! -e ../tmp && ! -e ../.local ]]
    mkdir ../.local
    # Reject a missing explicit workspace before mkdir can create the common work root.
    for missing in "$FIXTURE_ROOT/.local/WORK" "$workspace/missing"; do
        if VOYEMU_WORK_DIR=$missing bash -c 'source ../src/dev/scratch.sh'; then
            echo "Created missing workspace: $missing" >&2
            exit 1
        fi
        status=0
        VOYEMU_WORK_DIR=$missing bash ../src/prepare/kernel/kernel-tool.sh || status=$?
        [[ $status == 1 && ! -e $missing && ! -e ../.local/work ]] || exit 1
    done
    mkdir ../.local/work
    # On case-insensitive volumes neither spelling may allocate a common tmp/.
    for alias in "${FIXTURE_ROOT%/*}/CHECKOUT" "$FIXTURE_ROOT/.local/WORK"; do
        if [[ $alias -ef .. || $alias -ef ../.local/work ]]; then
            if VOYEMU_WORK_DIR=$alias bash -c 'source ../src/dev/scratch.sh'; then
                echo "Accepted workspace alias: $alias" >&2
                exit 1
            fi
            status=0
            VOYEMU_WORK_DIR=$alias bash ../src/prepare/kernel/kernel-tool.sh || status=$?
            if [[ $status != 1 || -e $alias/tmp ]]; then
                echo "Kernel scratch escaped to $alias (status $status)" >&2
                exit 1
            fi
        fi
    done
    (
        # A relative public call with an exported CDPATH must still resolve one physical
        # root: cd would otherwise print its resolution next to pwd -P there. Neutralize a
        # CDPATH inherited from the parent here, but export a real one for the tested script.
        cd ..
        mkdir "cdpath private work"
        private=$(CDPATH= cd -P -- "cdpath private work" && pwd -P)
        export CDPATH=.
        for invalid in "$FIXTURE_ROOT" "$FIXTURE_ROOT/.local/work"; do
            status=0
            VOYEMU_WORK_DIR=$invalid bash src/prepare/kernel/kernel-tool.sh || status=$?
            if [[ $status != 1 || -e $invalid/tmp ]]; then
                echo "Kernel scratch escaped to $invalid with CDPATH (status $status)" >&2
                exit 1
            fi
        done
        status=0
        VOYEMU_WORK_DIR=$private bash src/prepare/kernel/kernel-tool.sh || status=$?
        if [[ $status != 91 || ! -d "cdpath private work/tmp" ]]; then
            echo "Kernel tool rejected its CDPATH workspace (status $status)" >&2
            exit 1
        fi
    )
    source ../src/dev/scratch.sh
    [[ $scratch == "$workspace/tmp" && $TMPDIR == "$scratch" ]]
)
# No workspace: respect TMPDIR and allocate different random directories even without any job ID.
unset VOYEMU_WORK_DIR
export TMPDIR="$workspace/tmp"
source "$src/dev/scratch.sh"
PATH=${PATH#*:}
first=$(mktemp -d "$scratch/anonymous.XXXXXXXX")
second=$(mktemp -d "$scratch/anonymous.XXXXXXXX")
[[ $first != "$second" && $first == "$workspace/tmp/"* && $second == "$workspace/tmp/"* ]]

# Sourced by Bash entry points before allocating their own mktemp directories.
# A selected workspace takes precedence over an inherited system TMPDIR.
if [[ -n ${VOYEMU_WORK_DIR:-} ]]; then
    # Hooks and standalone callers can start in a subdirectory or outside the checkout.
    scratch_project=$(CDPATH= cd -P -- "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P) || exit 1
    [[ -d $VOYEMU_WORK_DIR && $VOYEMU_WORK_DIR == /* && $VOYEMU_WORK_DIR != / && $VOYEMU_WORK_DIR != *//* &&
       $VOYEMU_WORK_DIR != "$scratch_project" && $VOYEMU_WORK_DIR != "$scratch_project/.local/work" ]] || exit 1
    # Existing directories can also be named with different case on the same volume.
    [[ ! $VOYEMU_WORK_DIR -ef $scratch_project && ! $VOYEMU_WORK_DIR -ef $scratch_project/.local/work ]] || exit 1
    unset scratch_project
    # Check existing ancestors before mkdir: a symlink or '..' must not create outside files.
    ancestor=$VOYEMU_WORK_DIR
    while [[ $ancestor != / ]]; do
        [[ ! -L $ancestor && $ancestor != */.. && $ancestor != */. && $ancestor != */ ]] || exit 1
        ancestor=${ancestor%/*}
        ancestor=${ancestor:-/}
    done
    unset ancestor
    scratch=$VOYEMU_WORK_DIR/tmp
    [[ ! -L $scratch ]] || exit 1
else
    scratch=${TMPDIR:-/tmp}
    [[ $scratch == /* ]] || exit 1
fi
mkdir -p -- "$scratch"
export TMPDIR="$scratch"

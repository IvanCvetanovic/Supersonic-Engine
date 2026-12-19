#!/usr/bin/env bash
# The statement-deletion sweeps of the review pass of S27: every single-line statement the pass ADDED to a file (the hunks of `git diff -U0 04c6313 -- <file>`, 04c6313 being the tip
# the review began from) is deleted in turn in the scratch worktree, the suites that can see it are rebuilt and run, and the file is restored.
# usage: tools/run_review_sweeps.sh <scratch worktree> <output dir>
set -u
WT="${1:?scratch worktree}"; OUT="${2:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=04c6313
mkdir -p "$OUT"
sweep() { python3 "$HERE/sweep.py" "$WT" "$OUT" "$1" 0 0 "$2" "$3" ${4:-} > "$OUT/sweep-$3.tsv" 2> "$OUT/sweep-$3.err"; }
sweep src/core/AudioSystem.cpp     test_feedback,test_audio   audiosystem
sweep src/core/Effects.cpp         test_feedback,test_scripts effects
sweep src/editor/InspectorPanel.cpp test_feedback             inspectorpanel
echo done > "$OUT/sweeps.done"

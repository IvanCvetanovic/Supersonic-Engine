#!/usr/bin/env bash
# The statement-deletion sweeps of S27: every single-line statement the card ADDED to a file (the hunks of `git diff -U0 3e4620e -- <file>`, 3e4620e being the Wave 3
# integration tip the lane started from) is deleted in turn in the scratch worktree, the suites that can see it are rebuilt and run, and the file is restored.
# usage: tools/run_sweeps.sh <scratch worktree> <output dir>      (about half an hour with two jobs)
set -u
WT="${1:?scratch worktree}"; OUT="${2:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=3e4620e
mkdir -p "$OUT"
sweep() { python3 "$HERE/sweep.py" "$WT" "$OUT" "$1" 0 0 "$2" "$3" ${4:-} > "$OUT/sweep-$3.tsv" 2> "$OUT/sweep-$3.err"; }
sweep src/core/PresentationRandom.cpp  test_feedback                                   presentationrandom
sweep src/core/Effects.cpp             test_feedback,test_scripts                       effects
sweep src/core/SoundCue.cpp            test_feedback                                   soundcue
sweep src/core/AnimationFeedback.cpp   test_feedback,test_simdriver                     animationfeedback
sweep src/core/ScriptEffectsBlock.cpp  test_feedback,test_scriptabi,test_scripts        effectsblock
sweep src/core/ScriptEngine.cpp        test_feedback,test_scripts,test_scriptabi,test_simdriver   scriptengine
sweep src/core/AudioSystem.cpp         test_feedback,test_audio                         audiosystem
sweep src/core/AssetRepointer.cpp      test_feedback                                   assetrepointer
sweep src/core/ComponentCodec.cpp      test_serialize,test_feedback                     componentcodec
echo done > "$OUT/sweeps.done"

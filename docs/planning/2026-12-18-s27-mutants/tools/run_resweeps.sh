#!/usr/bin/env bash
# The second tier of the S27 statement sweeps: only the lines that survived run_sweeps.sh (listed in results/sweep-*.tsv), against the suite as it stood after the tests
# written for them (SWEEP_ONLY is sweep.py's own switch for this). Results are results/resweep-<tag>.tsv.
# usage: tools/run_resweeps.sh <scratch worktree> <output dir>
set -u
WT="${1:?scratch worktree}"; OUT="${2:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=3e4620e
mkdir -p "$OUT"
re() { SWEEP_ONLY="$4" python3 "$HERE/sweep.py" "$WT" "$OUT" "$1" 0 0 "$2" "$3" > "$OUT/resweep-$3.tsv" 2> "$OUT/resweep-$3.err"; }
re src/core/PresentationRandom.cpp  test_feedback                                   presentationrandom 23
re src/core/Effects.cpp             test_feedback,test_scripts                       effects            64,66,93,110,116,130,180
re src/core/SoundCue.cpp            test_feedback                                   soundcue           25,60,161,176,223,235,247,249,263
re src/core/AnimationFeedback.cpp   test_feedback,test_simdriver                     animationfeedback  15,73,82,94,97
re src/core/ScriptEngine.cpp        test_feedback,test_scripts,test_scriptabi,test_simdriver   scriptengine 1718,1725,2067,2097
re src/core/AudioSystem.cpp         test_feedback,test_audio                         audiosystem        105,106,128,129,313,317,488,489,491,574,576,578,584,610,616,644
echo done > "$OUT/resweeps.done"

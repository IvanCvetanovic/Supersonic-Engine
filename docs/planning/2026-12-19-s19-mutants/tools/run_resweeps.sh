#!/usr/bin/env bash
# The second tier of S19's statement sweeps: the statements the first tier left alive (read from its results) deleted again, against the FINAL tests of the card and all eight suites that
# can see any of them (the first tier ran only the suites that cover each file, and ran before the cases its survivors asked for were written).
# usage: tools/run_resweeps.sh <scratch worktree, with the final tests in it> <first tier's results dir> <output dir>
set -u
WT="${1:?scratch worktree}"; FIRST="${2:?first tier results dir}"; OUT="${3:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=9be84c5
mkdir -p "$OUT"
ALL=test_scenemanager,test_serialize,test_undo,test_determinism,test_replay,test_simdriver,test_scriptabi,test_scripts
declare -A FILES=( [globalstate]=src/core/GlobalState.cpp [sceneswitch]=src/core/SceneSwitch.cpp [globalsblock]=src/core/ScriptGlobalsBlock.cpp
                   [recordingsession]=src/core/RecordingSession.cpp [scenemanager]=src/core/SceneManager.cpp [sceneserializer]=src/core/SceneSerializer.cpp
                   [statehash]=src/core/StateHash.cpp [inputrecording]=src/core/InputRecording.cpp [simulationdriver]=src/core/SimulationDriver.cpp [componentcodec]=src/core/ComponentCodec.cpp )
for tag in "${!FILES[@]}"; do
  lines="$(awk -F'\t' -v t="$tag" '$2=="SURVIVED" { split($1, a, ":"); if (a[1]==t) printf "%s%s", (n++ ? "," : ""), a[2] }' "$FIRST/sweep-$tag.tsv")"
  [ -z "$lines" ] && continue
  SWEEP_ONLY="$lines" python3 "$HERE/sweep.py" "$WT" "$OUT" "${FILES[$tag]}" 0 0 "$ALL" "$tag" > "$OUT/resweep-$tag.tsv" 2> "$OUT/resweep-$tag.err"
done
echo done > "$OUT/resweeps.done"

#!/usr/bin/env bash
# The statement-deletion sweeps of S19: every single-line statement the card ADDED to a file (the hunks of `git diff -U0 9be84c5 -- <file>`, 9be84c5 being the Wave 3
# integration tip the lane started from; a file the card made is every line of it) is deleted in turn in the scratch worktree, the suites that can see it are rebuilt
# and run, and the file is restored. The files are the code whose BITS a hash, a recording or a replay depends on: the globals store and its fold, the hash's two terms, the
# Switch rules, the scene reader's Switch and globals paths, the scene manager's mode and answer, the replay file's `load` line, the recording session's load compare, the
# driver's run tick, the scene's flag in the codec, and the script ABI's globals block.
# usage: tools/run_sweeps.sh <scratch worktree> <output dir>
set -u
WT="${1:?scratch worktree}"; OUT="${2:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=9be84c5
mkdir -p "$OUT"
STORE=test_scenemanager,test_serialize,test_undo,test_determinism,test_scriptabi
SWITCH=test_scenemanager,test_serialize,test_undo,test_determinism,test_scripts
RECORD=test_replay,test_simdriver,test_scenemanager,test_determinism
BLOCK=test_scriptabi,test_scripts
sweep() { python3 "$HERE/sweep.py" "$WT" "$OUT" "$1" 0 0 "$2" "$3" ${4:-} > "$OUT/sweep-$3.tsv" 2> "$OUT/sweep-$3.err"; }
sweep src/core/GlobalState.cpp         $STORE,test_scripts   globalstate
sweep src/core/StateHash.cpp           $STORE,test_scripts   statehash
sweep src/core/SceneSwitch.cpp         $SWITCH               sceneswitch
sweep src/core/ScriptGlobalsBlock.cpp  $BLOCK                globalsblock
sweep src/core/RecordingSession.cpp    $RECORD               recordingsession
sweep src/core/InputRecording.cpp      $RECORD               inputrecording
sweep src/core/SimulationDriver.cpp    $RECORD               simulationdriver
sweep src/core/SceneManager.cpp        $SWITCH,test_scriptabi scenemanager
sweep src/core/SceneSerializer.cpp     $SWITCH,test_scriptabi sceneserializer
sweep src/core/ComponentCodec.cpp      $SWITCH               componentcodec
echo done > "$OUT/sweeps.done"

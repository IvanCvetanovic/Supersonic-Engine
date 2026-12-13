#!/bin/bash
# tier 3: the statements whose kill or survival needed a case written late, or a re-run after the sweep tool stopped counting the timing test of S4's getWorldPosition as a kill.
# usage: tier3.sh TREE_DIR   (copies the CURRENT tests into the tree first)
# The checkout this file is in, found from the file and not written down; the sweeps' output folder is the second environment variable (S14_SWEEP_OUT) and a scratch folder beside the tree by default.
REPO=$(cd "$(dirname "$0")/../../../.." && pwd)
T=$REPO/docs/planning/2026-12-13-s14-mutants/tools
WT=$1
OUT=${S14_SWEEP_OUT:-$REPO/../w2-evidence/S14/sweeps}
mkdir -p "$OUT"
export SWEEP_BASE=1ff6593
for t in test_scriptabi test_scripts test_uiinput test_uinav test_uilayer test_uicanvas test_replay test_input test_events test_serialize test_simdriver test_assetdatabase test_undo; do
  [ -f $REPO/tests/$t.cpp ] && cp $REPO/tests/$t.cpp $WT/tests/$t.cpp
done
cd $T
run() { # tag file lines suites
  SWEEP_ONLY=$3 xvfb-run -a python3 sweep.py $WT $OUT/$1 $2 0 0 $4 $1 > $OUT/$1.tsv 2>&1
  echo "T3_DONE $1" >> $OUT/progress.txt
}
run uit3 src/core/UIInput.cpp 586,772 test_uiinput,test_uinav,test_replay
run uct3 src/core/UICanvas.cpp 679,735 test_uinav,test_uiinput,test_uicanvas,test_uilayer
run ust3 src/core/UISystem.cpp 119,127,138,186,899,947 test_uilayer,test_uiinput,test_uinav,test_uicanvas,test_scriptabi,test_replay
run set3 src/core/ScriptEngine.cpp 528,607,640 test_scriptabi,test_scripts,test_uiinput,test_events,test_simdriver
echo "T3_ALL_DONE $WT" >> $OUT/progress.txt

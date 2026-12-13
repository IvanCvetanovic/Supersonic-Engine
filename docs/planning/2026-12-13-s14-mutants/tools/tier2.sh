#!/bin/bash
# usage: tier2.sh TREE_DIR TAG:FILE:SUITES ...   (runs, for each TAG, the survivors of sweeps/TAG.tsv against the wider suites, into sweeps/TAGt2.tsv)
# The checkout this file is in, found from the file and not written down; the sweeps' output folder is the second environment variable (S14_SWEEP_OUT) and a scratch folder beside the tree by default.
REPO=$(cd "$(dirname "$0")/../../../.." && pwd)
T=$REPO/docs/planning/2026-12-13-s14-mutants/tools
WT=$1; shift
OUT=${S14_SWEEP_OUT:-$REPO/../w2-evidence/S14/sweeps}
mkdir -p "$OUT"
export SWEEP_BASE=1ff6593
for t in test_scriptabi test_scripts test_uiinput test_uinav test_uilayer test_uicanvas test_replay test_input test_events test_serialize test_simdriver test_assetdatabase test_undo; do
  [ -f $REPO/tests/$t.cpp ] && cp $REPO/tests/$t.cpp $WT/tests/$t.cpp
done
cd $T
for spec in "$@"; do
  tag=${spec%%:*}; rest=${spec#*:}; file=${rest%%:*}; suites=${rest#*:}
  lines=$(grep -P "^$tag:\d+\tSURVIVED" $OUT/$tag.tsv | sed "s/^$tag:\([0-9]*\)\t.*/\1/" | paste -sd, -)
  if [ -z "$lines" ]; then echo "# $tag: no survivors" > $OUT/${tag}t2.tsv; echo "T2_DONE $tag" >> $OUT/progress.txt; continue; fi
  SWEEP_ONLY=$lines xvfb-run -a python3 sweep.py $WT $OUT/${tag}t2 $file 0 0 $suites ${tag}t2 > $OUT/${tag}t2.tsv 2>&1
  echo "T2_DONE $tag" >> $OUT/progress.txt
done
echo "T2_ALL_DONE $WT" >> $OUT/progress.txt

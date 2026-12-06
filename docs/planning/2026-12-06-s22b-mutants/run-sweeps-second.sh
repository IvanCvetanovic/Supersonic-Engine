#!/bin/bash
# The second look: the sweeps of S22b once more, against the tip with the cases the first look asked for. The survivors of the first look
# for the files whose lines did not move (--survivors <first tsv>), ColliderEdit.cpp whole. The paths are the cloud box's.
export SWEEP_DIR=/tmp/w1-sweep-s22b-second
export SWEEP_OUT=/home/user/w1-evidence/S22b/sweep-second
export SWEEP_LIB=/tmp/w1-sweep-libs2/libSupersonicCore.a
export SWEEP_GLFW=/tmp/w1-sweep-libs2/libglfw3.a
FIRST=/home/user/w1-evidence/S22b/sweep-final
mkdir -p "$SWEEP_OUT"
cd /home/user/w1c/docs/planning/2026-12-06-s22b-mutants
python3 sweep.py geometry src/core/ColliderGeometry.cpp 1-200 test_collideredit,test_debugdraw 3 --survivors $FIRST/geometry.tsv > "$SWEEP_OUT/geometry.log" 2>&1
python3 sweep.py raycast src/core/Raycast.cpp 121-309 test_raycast,test_collideredit 3 --survivors $FIRST/raycast.tsv > "$SWEEP_OUT/raycast.log" 2>&1
python3 sweep.py gizmo src/editor/ColliderGizmo.cpp 1-160 test_collideredit 3 --survivors $FIRST/gizmo.tsv > "$SWEEP_OUT/gizmo.log" 2>&1
python3 sweep.py debugdraw src/core/DebugDraw.cpp 340-421 test_debugdraw,test_collideredit 3 --survivors $FIRST/debugdraw.tsv > "$SWEEP_OUT/debugdraw.log" 2>&1
python3 sweep.py edit src/editor/ColliderEdit.cpp 1-700 test_collideredit 3 > "$SWEEP_OUT/edit.log" 2>&1
echo finished > "$SWEEP_OUT/DONE"

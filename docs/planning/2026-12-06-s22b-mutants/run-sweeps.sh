#!/bin/bash
# The statement-deletion sweeps of S22b, one after the other, against a snapshot of HEAD. The paths are the cloud box's.
export SWEEP_DIR=/tmp/w1-sweep-s22b-final
export SWEEP_OUT=/home/user/w1-evidence/S22b/sweep-final
export SWEEP_LIB=/tmp/w1-sweep-libs/libSupersonicCore.a
export SWEEP_GLFW=/tmp/w1-sweep-libs/libglfw3.a
mkdir -p "$SWEEP_OUT"
cd /home/user/w1c/docs/planning/2026-12-06-s22b-mutants
python3 sweep.py geometry src/core/ColliderGeometry.cpp 1-200 test_collideredit,test_debugdraw 2 > "$SWEEP_OUT/geometry.log" 2>&1
python3 sweep.py viewporttool src/editor/ViewportTool.cpp 1-40 test_collideredit 2 > "$SWEEP_OUT/viewporttool.log" 2>&1
python3 sweep.py raycast src/core/Raycast.cpp 121-309 test_raycast,test_collideredit 2 > "$SWEEP_OUT/raycast.log" 2>&1
python3 sweep.py gizmo src/editor/ColliderGizmo.cpp 1-160 test_collideredit 2 > "$SWEEP_OUT/gizmo.log" 2>&1
python3 sweep.py debugdraw src/core/DebugDraw.cpp 340-421 test_debugdraw,test_collideredit 2 > "$SWEEP_OUT/debugdraw.log" 2>&1
python3 sweep.py edit src/editor/ColliderEdit.cpp 1-700 test_collideredit 2 > "$SWEEP_OUT/edit.log" 2>&1
echo finished > "$SWEEP_OUT/DONE"

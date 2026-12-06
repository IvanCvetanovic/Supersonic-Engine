#!/bin/bash
# The statement-deletion sweep of the review and fix pass: the functions and statements it created or changed, against a snapshot of HEAD.
# The paths are the cloud box's.
export SWEEP_DIR=/tmp/w1-sweep-s22b-review
export SWEEP_OUT=/home/user/w1-evidence/S22b/review-fix/sweep
export SWEEP_LIB=/tmp/w1-sweep-libs-fix/libSupersonicCore.a
export SWEEP_GLFW=/tmp/w1-sweep-libs-fix/libglfw3.a
mkdir -p "$SWEEP_OUT"
cd "$(dirname "$0")"
# ColliderEdit.cpp: the statements of BeginDrag and ApplyDrag the pass changed or added (the rest of both was swept by the first and second looks); ViewportTool.cpp whole (ReleaseTransformGizmo is new).
python3 sweep.py review-edit src/editor/ColliderEdit.cpp 236-247,313-320,330-339,345-360,363-377 test_collideredit 2 > "$SWEEP_OUT/edit.log" 2>&1
python3 sweep.py review-viewporttool src/editor/ViewportTool.cpp 1-50 test_collideredit 2 > "$SWEEP_OUT/viewporttool.log" 2>&1
echo finished > "$SWEEP_OUT/DONE"

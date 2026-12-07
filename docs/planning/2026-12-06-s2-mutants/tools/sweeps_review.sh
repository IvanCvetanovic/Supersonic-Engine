#!/bin/bash
# The statement-deletion sweeps of the REVIEW PASS of S2: the code the review pass wrote or changed, on the sources of the commit that carries this folder, plus the lines of the first pass the
# review found its sweeps had stopped short of (StateHash.cpp 321-332, ComponentCodec.cpp 431-433, PhysicsQueries.cpp 1488-1503, ScriptEngine.cpp 1514, SampleScripts.cpp 607-608 of the first S2 commit).
# One scratch worktree and one build tree, as sweeps.sh (it must NOT be the tree a mutant run is using: both write the sources). sweep.py deletes one single-line statement at a time from the range,
# builds the suites named, runs them, restores the file; a deletion that does not compile is NOT-A-MUTANT.
WT=${WT:-/tmp/w1-mut-s2r}
OUT=${OUT:-/tmp/s2-review-sweeps}
S=$(dirname "$0")/sweep.py
mkdir -p "$OUT"
cd "$WT" || exit 2
sweep() { python3 "$S" "$WT" "$OUT" "$@"; }
CCS=test_character,test_scripts,test_contacts
sweep src/core/CharacterController.cpp 41 64 $CCS W1 > "$OUT/cc1.tsv"
sweep src/core/CharacterController.cpp 67 77 $CCS W2 > "$OUT/cc2.tsv"
sweep src/core/CharacterController.cpp 80 91 $CCS W3 > "$OUT/cc3.tsv"
sweep src/core/CharacterController.cpp 125 149 $CCS W4 > "$OUT/cc4.tsv"
sweep src/core/CharacterController.cpp 153 163 $CCS W5 > "$OUT/cc5.tsv"
sweep src/core/CharacterController.cpp 175 195 $CCS W6 > "$OUT/cc6.tsv"
sweep src/core/CharacterController.cpp 201 205 $CCS W7 > "$OUT/cc7.tsv"
sweep src/core/CharacterController.cpp 211 215 $CCS W8 > "$OUT/cc8.tsv"
sweep src/core/CharacterController.cpp 222 227 $CCS W9 > "$OUT/cc9.tsv"
sweep src/core/CharacterController.cpp 255 260 $CCS W10 > "$OUT/cc10.tsv"
sweep src/core/CharacterController.cpp 270 285 $CCS W11 > "$OUT/cc11.tsv"
sweep src/core/CharacterController.cpp 310 333 $CCS W12 > "$OUT/cc12.tsv"
sweep src/core/CharacterController.cpp 357 390 $CCS W13 > "$OUT/cc13.tsv"
sweep src/core/CharacterController.cpp 411 431 $CCS W14 > "$OUT/cc14.tsv"
sweep src/core/CharacterController.cpp 483 487 $CCS W15 > "$OUT/cc15.tsv"
sweep src/core/CharacterController.cpp 571 581 $CCS W16 > "$OUT/cc16.tsv"
sweep src/core/CharacterController.cpp 606 663 $CCS W17 > "$OUT/cc17.tsv"
sweep src/core/ContactSurface.cpp 29 44 test_contacts,test_character,test_scripts X1 > "$OUT/cs1.tsv"
sweep src/core/ContactSurface.cpp 88 111 test_contacts,test_character,test_scripts X2 > "$OUT/cs2.tsv"
sweep src/core/EntityIds.cpp 201 212 test_contacts,test_character,test_scripts,test_serialize X3 > "$OUT/ids.tsv"
sweep src/core/ComponentCodec.cpp 1106 1110 test_serialize,test_undo,test_character X4 > "$OUT/codec.tsv"
sweep src/core/StateHash.cpp 295 335 test_determinism,test_character X5 > "$OUT/hash.tsv"
sweep src/core/ComponentCodec.cpp 413 435 test_serialize,test_undo,test_character X6 > "$OUT/codec-write.tsv"
sweep src/core/PhysicsQueries.cpp 1486 1504 test_shapecast X7 > "$OUT/queries.tsv"
sweep src/core/ScriptEngine.cpp 1510 1530 test_scripts,test_scriptabi,test_character X8 > "$OUT/se.tsv"
sweep plugins/sample_scripts/SampleScripts.cpp 590 620 test_character,test_scripts X9 GameScripts > "$OUT/plugin.tsv"

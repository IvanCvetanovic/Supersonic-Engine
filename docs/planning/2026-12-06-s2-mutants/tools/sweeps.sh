#!/bin/bash
# The statement-deletion sweeps of S2 (the line ranges are those of the commit that carries this folder). One scratch worktree and one build tree:
#   git worktree add /tmp/w1-mut-s2 <commit>; cmake -S /tmp/w1-mut-s2 -B /tmp/w1-mut-s2/build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
#   (the editor is not built: it has no gate here), then every target the suites below need built once.
# sweep.py deletes one single-line statement at a time from the range, builds the suites named, runs them, restores the file; a deletion that does not compile is NOT-A-MUTANT.
WT=${WT:-/tmp/w1-mut-s2}
OUT=${OUT:-/tmp/s2-sweeps}
S=$(dirname "$0")/sweep.py
mkdir -p "$OUT"
cd "$WT" || exit 2
sweep() { python3 "$S" "$WT" "$OUT" "$@"; }
sweep src/core/CharacterController.cpp 1 540 test_character,test_scripts CC > "$OUT/cc.tsv"
sweep src/core/ContactSurface.cpp 1 109 test_contacts,test_character CS > "$OUT/cs.tsv"
sweep src/core/PhysicsSystem.cpp 190 204 test_physics,test_character,test_scripts UF > "$OUT/clamp.tsv"
sweep src/core/PhysicsSystem.cpp 526 715 test_physics,test_character,test_scripts PB > "$OUT/phase-a.tsv"
sweep src/core/PhysicsSystem.cpp 834 836 test_physics,test_character,test_scripts UA > "$OUT/update-a.tsv"
sweep src/core/PhysicsSystem.cpp 907 914 test_physics,test_character,test_scripts UB > "$OUT/update-b.tsv"
sweep src/core/PhysicsSystem.cpp 939 941 test_physics,test_character,test_scripts UC > "$OUT/update-c.tsv"
sweep src/core/PhysicsSystem.cpp 1014 1018 test_physics,test_character,test_scripts UD > "$OUT/update-d.tsv"
sweep src/core/PhysicsSystem.cpp 2109 2117 test_physics,test_character,test_scripts UE > "$OUT/update-e.tsv"
sweep src/core/ScriptEngine.cpp 1166 1264 test_scripts,test_scriptabi,test_character SE > "$OUT/se1.tsv"
sweep src/core/ScriptEngine.cpp 1303 1339 test_scripts,test_scriptabi,test_character SF > "$OUT/se2.tsv"
sweep src/core/ScriptEngine.cpp 1513 1513 test_scripts,test_scriptabi,test_character SG > "$OUT/se3.tsv"
sweep src/core/ScriptEngine.cpp 1526 1526 test_scripts,test_scriptabi,test_character SH > "$OUT/se4.tsv"
sweep src/core/StateHash.cpp 295 320 test_determinism,test_character SH1 > "$OUT/hash.tsv"
sweep src/core/ComponentCodec.cpp 413 430 test_serialize,test_undo,test_character CD1 > "$OUT/codec-write.tsv"
sweep src/core/ComponentCodec.cpp 1094 1122 test_serialize,test_undo,test_character CD2 > "$OUT/codec-read.tsv"
sweep src/core/PhysicsQueries.cpp 1524 1538 test_shapecast RB > "$OUT/band.tsv"
sweep plugins/sample_scripts/SampleScripts.cpp 508 578 test_character,test_scripts PL GameScripts > "$OUT/plugin.tsv"
sweep src/core/Components.hpp 1431 1438 test_character,test_physics,test_scripts,test_serialize CH > "$OUT/lock-to-plane.tsv"   # a header: every target rebuilds, minutes a row

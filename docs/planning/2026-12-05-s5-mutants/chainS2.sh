#!/bin/bash
# A second look at the statements the first sweep left SURVIVED, against the suites as they are at the tip (cases were added for them).
S=/home/user/w1-evidence/S5/sweep
export SWEEP_DIR=/tmp/w1-sweep2 SWEEP_OUT=$S/out2
P="python3 $S/sweep.py"
J=${SWEEP_JOBS:-2}
run() { local label=$1; shift; echo "== $label START $(date +%T)" >> $S/chainS2.status; $P "$label" "$@" --survivors $S/out/$label.tsv >> $S/chainS2.log 2>&1; echo "== $label done EXIT $? $(date +%T)" >> $S/chainS2.status; }
run elc  src/core/EntityListCodec.cpp 16-255 test_prefabtree,test_serialize,test_scriptabi,test_hierarchy,test_undo $J
run act  src/core/Activation.cpp 1-73 test_activation,test_determinism,test_scriptabi,test_undo $J
run ts   src/core/TransformSystem.cpp 270-395 test_hierarchy,test_prefabtree,test_activation,test_scriptabi $J
run ps   src/core/PrefabSerializer.cpp 40-82,91-94,126-128,160-166,177-212,234-235 test_prefabtree,test_serialize,test_activation $J
run se   src/core/ScriptEngine.cpp 443-520,1020-1025,1133-1146,1360-1426 test_scriptabi,test_activation,test_hierarchy $J
run cc   src/core/ComponentCodec.cpp 160-198,857-869 test_serialize,test_undo,test_activation,test_prefabtree $J
run sh   src/core/StateHash.cpp 82-83,238-242,390-403 test_determinism,test_activation $J
echo "== CHAIN-S2-DONE" >> $S/chainS2.status

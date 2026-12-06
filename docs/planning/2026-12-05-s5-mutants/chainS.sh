#!/bin/bash
# Statement-deletion sweeps over the functions S5 created, run one after another (jobs=2 each).
S=/home/user/w1-evidence/S5/sweep
P="python3 $S/sweep.py"
J=${SWEEP_JOBS:-2}
run() { echo "== $1 START $(date +%T)" >> $S/chainS.status; shift; "$@" >> $S/chainS.log 2>&1; echo "== done EXIT $? $(date +%T)" >> $S/chainS.status; }
run elc  $P elc  src/core/EntityListCodec.cpp 16-255 test_prefabtree,test_serialize,test_scriptabi,test_hierarchy,test_undo $J
run act  $P act  src/core/Activation.cpp 1-73 test_activation,test_determinism,test_scriptabi,test_undo $J
run dele $P dele src/editor/SceneHierarchyPanel.cpp 51-62 test_hierarchy $J
run ts   $P ts   src/core/TransformSystem.cpp 270-395 test_hierarchy,test_prefabtree,test_activation,test_scriptabi $J
run ps   $P ps   src/core/PrefabSerializer.cpp 40-82,91-94,126-128,160-166,177-212,234-235 test_prefabtree,test_serialize,test_activation $J
run se   $P se   src/core/ScriptEngine.cpp 443-520,1020-1025,1133-1146,1360-1426 test_scriptabi,test_activation,test_hierarchy $J
run cc   $P cc   src/core/ComponentCodec.cpp 160-198,857-869 test_serialize,test_undo,test_activation,test_prefabtree $J
run sh   $P sh   src/core/StateHash.cpp 82-83,238-242,390-403 test_determinism,test_activation $J
echo "== CHAIN-S-DONE" >> $S/chainS.status

#!/bin/bash
cd /home/user/w4b
export MUT_WT=/home/user/w4b MUT_BUILD=/home/user/w4b/build-check/release
S=/tmp/claude-0/s/275387555669/scratchpad/s31
E=/home/user/w4-evidence/S31
ninja -C $MUT_BUILD -j2 test_assetwatcher > $E/hdrrerun-baseline-build.log 2>&1
(cd $MUT_WT && $MUT_BUILD/tests/test_assetwatcher | tail -1) > $E/hdrrerun-baseline.txt 2>&1
python3 $S/mut.py run $S/specs6.json $E/mutants6
python3 $S/mut.py sweep src/core/AssetWatcher.hpp hdr $E/sweep4 186 187 188 189
python3 $S/mut.py sweep src/renderer/EnvironmentSlots.hpp hdr $E/sweep4 38 43 44 45 46 55 58 59 60
ninja -C $MUT_BUILD -j2 > $E/hdrrerun-restore-build.log 2>&1
echo HDR-RERUN-DONE

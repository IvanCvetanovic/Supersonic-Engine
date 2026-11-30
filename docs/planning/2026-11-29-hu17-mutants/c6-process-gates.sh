#!/usr/bin/env bash
# usage: c6-process-gates.sh <patch name>: applies the patch in /tmp/hu17-mut-c6, builds the mains and the hosts, and runs the three process-level gates whatever the suites said.
NAME="$1"
cd /tmp/hu17-mut-c6 && git checkout -q -- src && git apply /tmp/c6-patches/$NAME.patch || { echo "$NAME: PATCH DOES NOT APPLY"; exit 1; }
cmake --build build --parallel 4 --target SupersonicEngine SupersonicHeadless replay_stall_host headless_probe_host > /tmp/c6-pg-build.txt 2>&1 || { echo "$NAME: BUILD-FAIL"; git checkout -q -- src; exit 1; }
cd /home/user/engine-preflight
r1=passes; bash tools/verify-replay.sh --headless --exe /tmp/hu17-mut-c6/build/SupersonicHeadless --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0 > /tmp/c6-pg-vr.txt 2>&1 || r1=FAILS
r2=passes; bash docs/planning/2026-11-29-hu17-mutants/c6-exit-table.sh /tmp/hu17-mut-c6/build --engine > /tmp/c6-pg-et.txt 2>&1 || r2="FAILS($(grep -c '^FAIL' /tmp/c6-pg-et.txt))"
r3=passes; bash tools/verify-failed-start.sh --exe /tmp/hu17-mut-c6/build/SupersonicEngine --forward-host /tmp/hu17-mut-c6/build/tests/replay_stall_host > /tmp/c6-pg-fs.txt 2>&1 || r3=FAILS
echo "$NAME | verify-replay-headless:$r1 exit-table:$r2 failed-start-forward:$r3 | display=${DISPLAY:-none}"
cp /tmp/c6-pg-fs.txt /home/user/hu17-base/evidence-c6/mutants/$NAME/process-failed-start.txt 2>/dev/null
cp /tmp/c6-pg-et.txt /home/user/hu17-base/evidence-c6/mutants/$NAME/process-exit-table.txt 2>/dev/null
cd /tmp/hu17-mut-c6 && git checkout -q -- src

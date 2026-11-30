#!/usr/bin/env bash
# usage: c6-run-mutant.sh <patch name without .patch>
#   a scratch worktree of the C6 commit (plus the stage's last test additions) at /tmp/hu17-mut-c6 with a built tree in build/;
#   /tmp/hu17-mut-c6-clean is an UNMODIFIED checkout of the same (the working directory of the behaviour-only run).
#   results in /home/user/hu17-base/evidence-c6/mutants/<name>/
set -uo pipefail
NAME="$1"
PATCH=/tmp/c6-patches/$NAME.patch
EV=/home/user/hu17-base/evidence-c6/mutants/$NAME
rm -rf "$EV"; mkdir -p "$EV"
cd /tmp/hu17-mut-c6
git checkout -q -- src
if ! git apply "$PATCH" 2> "$EV/apply.txt"; then echo "$NAME: PATCH DOES NOT APPLY"; cat "$EV/apply.txt"; echo APPLY-FAIL > "$EV/verdict.txt"; exit 1; fi
targets="test_simdriver test_launchoptions test_hotreload test_replay SupersonicHeadless headless_probe_host"
NEEDS_ENGINE=0
case "$NAME" in c6-E10*|c6-E11*|c6-E12*|c6-A*) NEEDS_ENGINE=1; targets="$targets SupersonicEngine replay_stall_host" ;; esac
if ! cmake --build build --parallel 4 --target $targets > "$EV/build.txt" 2>&1; then
    echo "$NAME | BUILD-FAIL"; echo BUILD-FAIL > "$EV/verdict.txt"; grep -m3 "error" "$EV/build.txt"; git checkout -q -- src; exit 0
fi
filter() { grep -v "ScriptRegistry\|PlayMode\|AssetDatabase\|GltfLoader\|ConvexHullCache\|EventQueue\|\[Record\]\|\[Replay\]\|SceneSerializer\|Log\]\|SimulationDriver\]\|HotReload\]\|SupersonicApp\]\|\[Headless\]"; }
caught=""
run_suite() { # name cwd label
    local out="$EV/$3.txt"
    ( cd "$2" && timeout 600 "$4" 2>&1 | filter > "$out" )
    local line; line=$(grep -E "^$1:" "$out" | tail -1)
    echo "${line:-NO SUMMARY (crash or timeout)}"
}
a=$(run_suite test_simdriver /tmp/hu17-mut-c6 simdriver-mutated-cwd /tmp/hu17-mut-c6/build/tests/test_simdriver)
b=$(run_suite test_simdriver /tmp/hu17-mut-c6-clean simdriver-clean-cwd /tmp/hu17-mut-c6/build/tests/test_simdriver)
c=$(run_suite test_launchoptions /tmp/hu17-mut-c6/build/tests launchoptions /tmp/hu17-mut-c6/build/tests/test_launchoptions)
d=$(run_suite test_hotreload /tmp/hu17-mut-c6/build/tests hotreload /tmp/hu17-mut-c6/build/tests/test_hotreload)
e=$(run_suite test_replay /tmp/hu17-mut-c6/build/tests replay /tmp/hu17-mut-c6/build/tests/test_replay)
failed() { case "$1" in *", 0 failures"*) return 1 ;; *) return 0 ;; esac; }
for pair in "simdriver-text:$a" "simdriver-behaviour:$b" "launchoptions:$c" "hotreload:$d" "replay:$e"; do
    if failed "${pair#*:}"; then caught="$caught ${pair%%:*}"; fi
done
echo "$NAME | text-in-cwd: $a | clean-cwd (behaviour only): $b | launchoptions: $c | hotreload: $d | replay: $e" > "$EV/verdict.txt"
# the process-level gates, only where no suite caught it (cheap, and the point is to see what else would)
cd /home/user/engine-preflight
proc=""
if [ -z "$caught" ]; then
    if bash tools/verify-replay.sh --headless --exe /tmp/hu17-mut-c6/build/SupersonicHeadless --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0 > "$EV/verify-replay-headless.txt" 2>&1; then
        proc="$proc verify-replay-headless:passes"
    else
        proc="$proc verify-replay-headless:FAILS"; caught="$caught verify-replay-headless"
    fi
    ENGARG=""; [ $NEEDS_ENGINE = 1 ] && ENGARG="--engine"
    if bash docs/planning/2026-11-29-hu17-mutants/c6-exit-table.sh /tmp/hu17-mut-c6/build $ENGARG > "$EV/exit-table.txt" 2>&1; then
        proc="$proc exit-table:passes"
    else
        proc="$proc exit-table:FAILS($(grep -c '^FAIL' "$EV/exit-table.txt"))"; caught="$caught exit-table"
    fi
    if [ $NEEDS_ENGINE = 1 ]; then
        if bash tools/verify-failed-start.sh --exe /tmp/hu17-mut-c6/build/SupersonicEngine --forward-host /tmp/hu17-mut-c6/build/tests/replay_stall_host > "$EV/failed-start.txt" 2>&1; then
            proc="$proc failed-start-forward:passes"
        else
            proc="$proc failed-start-forward:FAILS"; caught="$caught failed-start-forward"
        fi
    fi
fi
echo "   process-level (run only where no suite failed):${proc:- not run}" >> "$EV/verdict.txt"
echo "   CAUGHT BY:${caught:- NOTHING}" >> "$EV/verdict.txt"
cat "$EV/verdict.txt" | sed 's/|.*|.*|.*|.*|/| .../' | head -4
cd /tmp/hu17-mut-c6 && git checkout -q -- src

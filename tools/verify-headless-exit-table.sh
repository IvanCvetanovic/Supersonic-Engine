#!/usr/bin/env bash
#
# THE EXIT-CODE TABLE of a headless run, read off REAL PROCESSES (HU17, C6; a standing gate since C7: `tools/check.sh headless` runs it).
#
# A suite can read what `RunHeadless` returns and what the parser says, and nothing in a suite can read what a MAIN returns: the status of
# `SupersonicHeadless` and of `SupersonicEngine --headless`, the stderr line a script greps, the branch's place before the engine's log sink. A main whose
# exit code or stderr line changes passed every unit case and every pinned replay (C6's mutants E10 to E12 were caught by this table and by nothing
# else), so every row here is a real process: its exit status, a sentence of its stderr or stdout, and whether it printed the `[Headless]` result line.
#
#   tools/verify-headless-exit-table.sh <build tree> [--engine]
#   tools/verify-headless-exit-table.sh <build tree> --selftest
#
# <build tree> holds SupersonicHeadless and tests/headless_probe_host (RunHeadless with one layer that quits, pauses or throws); with --engine,
# SupersonicEngine too (it needs the Vulkan loader to START, and no display: its headless branch comes before any window). It cds to the repository
# root (the scenes resolve against it), prints one PASS or FAIL line per row (31 with --engine, 23 without) and exits non-zero if any row failed.
#
# --selftest is the table's own control, because a table that passes a program that does nothing, or one whose status or words moved, is a gate that
# cannot fail: it builds a scratch tree whose SupersonicHeadless and headless_probe_host are WRAPPERS of the real ones, one that turns every exit status
# 2 into 1 and one that drops stderr, runs the table against each, and requires both to FAIL (and the table of an untouched wrapper to pass). It prints
# CONTROL BROKEN and exits 1 when one does not. It also runs one row against a program that hangs, with a limit of one second, which must fail with status 124.
#
# Every program is run under timeout(1) (SUPERSONIC_EXIT_TABLE_LIMIT seconds each, default 120; macOS has none, coreutils' gtimeout is used if it is there, and the script says when
# neither is): a main that hangs, which is what the rows aimed at the stall guard would do if the guard regressed, FAILS its row with status 124 and does not hang the step.
set -uo pipefail
B="${1:?usage: verify-headless-exit-table.sh <build tree> [--engine|--selftest]}"
ENGINE=0; SELFTEST=0
case "${2:-}" in --engine) ENGINE=1 ;; --selftest) SELFTEST=1 ;; "") ;; *) echo "unknown argument: $2" >&2; exit 2 ;; esac
# The scenes resolve against the repository root, and a tree given as a relative path is relative to where the caller stands.
B="$(cd "$B" && pwd)" || { echo "no build tree at $1" >&2; exit 2; }
cd "$(dirname "${BASH_SOURCE[0]}")/.."
SELF="$PWD/tools/verify-headless-exit-table.sh"
T="$(mktemp -d "${TMPDIR:-/tmp}/verify-headless-exit-table.XXXXXX")"
trap 'rm -rf "$T"' EXIT
HEADLESS="$B/SupersonicHeadless"
PROBE="$B/tests/headless_probe_host"
SCENE=assets/scenes/MainScene.scene
fails=0

LIMIT="${SUPERSONIC_EXIT_TABLE_LIMIT:-120}"
STOPPER=()
# (An array that may be empty is expanded as ${a[@]+"${a[@]}"}: under bash earlier than 4.4, macOS's /bin/bash 3.2, "${a[@]}" of an empty array is an unbound variable under `set -u`.)
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout "$LIMIT")
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout "$LIMIT")
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

# row <label> <expected exit> <stderr must contain, or -> <stdout must contain, or -> <result line expected: yes|no> <command...>
row() {
    local label="$1" want="$2" err="$3" out="$4" line="$5"; shift 5
    ${STOPPER[@]+"${STOPPER[@]}"} "$@" > "$T/out.txt" 2> "$T/err.txt"; local code=$?
    local ok=1 why=""
    [ "$code" = "$want" ] || { ok=0; why="$why exit $code (wanted $want$( [ "$code" = 124 ] && echo "; 124 is the limit of ${LIMIT}s: the program hung" ));"; }
    if [ "$err" != "-" ] && ! grep -qF -- "$err" "$T/err.txt"; then ok=0; why="$why stderr lacks '$err';"; fi
    if [ "$out" != "-" ] && ! grep -qF -- "$out" "$T/out.txt"; then ok=0; why="$why stdout lacks '$out';"; fi
    local has=no; grep -q '^\[Headless\] scene=' "$T/out.txt" && has=yes
    [ "$line" = "-" ] || [ "$line" = "$has" ] || { ok=0; why="$why result line: $has (wanted $line);"; }
    if [ $ok = 1 ]; then echo "PASS  $label"; else echo "FAIL  $label:$why"; fails=$((fails + 1)); fi
}

if [ $SELFTEST = 1 ]; then
    broken=0
    # A scratch tree whose two programs are WRAPPERS of the real ones, so that the table can be run against a program that behaves wrongly in one way.
    make_tree() {   # <name> <mode>
        local d="$T/$1" p
        mkdir -p "$d/tests"
        for p in SupersonicHeadless tests/headless_probe_host; do
            case "$2" in
                plain)    printf '#!/bin/sh\nexec "%s/%s" "$@"\n' "$B" "$p" > "$d/$p" ;;
                exit1)    printf '#!/bin/sh\n"%s/%s" "$@"; c=$?; if [ "$c" -eq 2 ]; then exit 1; fi; exit "$c"\n' "$B" "$p" > "$d/$p" ;;
                nostderr) printf '#!/bin/sh\nexec "%s/%s" "$@" 2>/dev/null\n' "$B" "$p" > "$d/$p" ;;
                nothing)  printf '#!/bin/sh\nexit 0\n' > "$d/$p" ;;
            esac
            chmod +x "$d/$p"
        done
    }
    expect_table() {   # <mode> <wanted: pass|fail> <what it shows>
        make_tree "$1" "$1"
        bash "$SELF" "$T/$1" > "$T/$1.txt" 2>&1; local code=$?
        if [ "$2" = pass ] && [ $code -eq 0 ]; then echo "  control held: $3 (exit 0, $(grep -c '^PASS' "$T/$1.txt") rows PASS)"
        elif [ "$2" = fail ] && [ $code -ne 0 ] && grep -q '^FAIL' "$T/$1.txt"; then echo "  control held: $3 (exit $code, $(grep -c '^FAIL' "$T/$1.txt") row(s) FAIL, the first: $(grep -m1 '^FAIL' "$T/$1.txt" | cut -c1-110))"
        else echo "CONTROL BROKEN: $3: the table exited $code for a tree it should $2 on" >&2; tail -n 3 "$T/$1.txt" >&2; broken=1; fi
    }
    echo "selftest: the table against wrappers of the real programs."
    expect_table plain pass "a wrapper that changes nothing passes (the wrapper does not break the table)"
    expect_table exit1 fail "a program that exits 1 where it exits 2 fails"
    expect_table nostderr fail "a program that says nothing on stderr fails"
    expect_table nothing fail "a program that does nothing and exits 0 fails"
    # A program that hangs fails its row with 124 and does not hang the table: the limit is one second for this row alone.
    if [ "${#STOPPER[@]}" -eq 0 ]; then
        echo "  NOT CHECKED: no timeout(1) here, so a hung program is not stopped and the control for it cannot run"
    else
        saved_stopper=("${STOPPER[@]}"); saved_fails=$fails; saved_limit=$LIMIT; STOPPER=("${saved_stopper[0]}" 1); LIMIT=1
        started_at=$SECONDS
        row "a program that hangs" 0 - - - sh -c 'exec sleep 60' > "$T/hang.txt"   # (not in $( ): a subshell would lose the row's count of its own failure)
        hang_line="$(cat "$T/hang.txt")"
        STOPPER=("${saved_stopper[@]}"); LIMIT=$saved_limit; hang_fails=$fails; fails=$saved_fails
        if [ "$hang_fails" -eq $((saved_fails + 1)) ] && printf '%s\n' "$hang_line" | grep -q '^FAIL.*124' && [ $((SECONDS - started_at)) -lt 20 ]; then
            echo "  control held: a program that hangs fails its row with 124 in $((SECONDS - started_at)) s ($hang_line)"
        else echo "CONTROL BROKEN: a program that hangs was not stopped and failed with 124: [$hang_line] after $((SECONDS - started_at)) s" >&2; broken=1; fi
    fi
    if [ $broken -ne 0 ]; then echo "selftest: CONTROL BROKEN" >&2; exit 1; fi
    echo "selftest: every control held."
    exit 0
fi

${STOPPER[@]+"${STOPPER[@]}"} "$HEADLESS" --scene "$SCENE" --frames 180 --record "$T/rec.replay" > /dev/null 2>&1
awk '$1=="checkpoint" && $2==180 {print "checkpoint 180 deadbeefdeadbeef"; next} {print}' "$T/rec.replay" > "$T/bad.replay"
${STOPPER[@]+"${STOPPER[@]}"} "$HEADLESS" --scene "$SCENE" --frames 1 --fixed-step 0.001 --record "$T/zero.replay" > /dev/null 2>&1
: > "$T/blocker"

row "0 a run"                                   0 -                   "result=ok"            yes "$HEADLESS" --scene "$SCENE" --frames 60
row "0 a replay that reproduced"                0 -                   "Replay reproduced 180 of 180" yes "$HEADLESS" --scene "$SCENE" --replay "$T/rec.replay"
row "0 a --frames prefix, with its note"        0 "100 to 179 were not run" "Replay reproduced 100 of 180" yes "$HEADLESS" --scene "$SCENE" --replay "$T/rec.replay" --frames 100
row "1 a replay that diverged"                  1 "did not reproduce" "result=diverged"      yes "$HEADLESS" --scene "$SCENE" --replay "$T/bad.replay"
row "1 a replay a pause stopped"                1 "stopped advancing" "result=stalled"       yes env SUPERSONIC_PROBE=stall@40 "$PROBE" --scene "$SCENE" --replay "$T/rec.replay"
row "1 short: a quit at tick 40 of 180"         1 "not a pass"        "result=short"         yes env SUPERSONIC_PROBE=quit@40 "$PROBE" --scene "$SCENE" --replay "$T/rec.replay"
row "1 short: a quit at tick 40 of --frames 100" 1 "not a pass"       "result=short"         yes env SUPERSONIC_PROBE=quit@40 "$PROBE" --scene "$SCENE" --frames 100
row "0 a quit in the last recorded tick"        0 -                   "result=ok"            yes env SUPERSONIC_PROBE=quit@180 "$PROBE" --scene "$SCENE" --replay "$T/rec.replay"
row "2 a scene that does not exist"             2 "the scene did not load" -                 no  "$HEADLESS" --scene tests/smoke/there_is_no_such_scene.scene --frames 5
row "2 no scene and not a game"                 2 "nothing to run"    -                      no  "$HEADLESS" --frames 5
row "2 an unreadable replay"                    2 "the replay file did not load" -           no  "$HEADLESS" --scene "$SCENE" --replay "$T/there_is_no_such.replay"
row "2 a replay with no recorded tick"          2 "holds no recorded tick" -                 no  "$HEADLESS" --scene "$SCENE" --replay "$T/zero.replay"
row "2 a recording that cannot be written"      2 "cannot be written" -                      no  "$HEADLESS" --scene "$SCENE" --frames 5 --record "$T/blocker/run.replay"
row "2 OnAttach throws"                         2 "[Headless] fatal: the probe's OnAttach threw" - no env SUPERSONIC_PROBE=throw-attach "$PROBE" --scene "$SCENE" --frames 30
row "2 OnFixedUpdate throws"                    2 "[Headless] fatal: the probe's OnFixedUpdate threw" - no env SUPERSONIC_PROBE=throw-tick@5 "$PROBE" --scene "$SCENE" --frames 30
row "2 OnDetach throws (was std::terminate, 134, after the result line)" 2 "[Headless] fatal: the probe's OnDetach threw" - no env SUPERSONIC_PROBE=throw-detach "$PROBE" --scene "$SCENE" --frames 30
row "2 a thrown int"                            2 "[Headless] fatal: unknown exception" -    no  env SUPERSONIC_PROBE=throw-int@5 "$PROBE" --scene "$SCENE" --frames 30
row "2 SupersonicHeadless refuses a command line" 2 "unrecognised option" -                  no  "$HEADLESS" --bogus
row "2 SupersonicHeadless refuses a bad flag AFTER a good run (it must not run the scene)" 2 "unrecognised option" - no "$HEADLESS" --scene "$SCENE" --frames 5 --bogus
row "2 SupersonicHeadless refuses --hidden"     2 "--headless and --hidden cannot both be given" - no "$HEADLESS" --hidden --frames 5
row "0 SupersonicHeadless --help prints the usage" 0 -                "Usage: SupersonicEngine [options]" no "$HEADLESS" --help
row "2 SupersonicHeadless --import-assets alone is the engine's, not a frame count's" 2 "--import-assets is SupersonicEngine's" - no "$HEADLESS" --import-assets
row "2 SupersonicHeadless --import-assets with a run is refused the same" 2 "--import-assets is SupersonicEngine's" - no "$HEADLESS" --import-assets --scene "$SCENE" --frames 5
if [ $ENGINE = 1 ]; then
    ENG="$B/SupersonicEngine"
    row "2 SupersonicEngine --headless --bogus"   2 "unrecognised option" -                  no  "$ENG" --headless --bogus
    row "2 SupersonicEngine --bogus --headless"   2 "unrecognised option" -                  no  "$ENG" --bogus --headless
    row "2 SupersonicEngine --headless --hidden"  2 "--headless and --hidden cannot both be given" - no "$ENG" --headless --hidden --frames 5
    row "2 SupersonicEngine --headless alone"     2 "needs --frames" -                       no  "$ENG" --headless
    row "1 SupersonicEngine --bogus stays 1"      1 "unrecognised option" -                  no  "$ENG" --bogus
    row "1 SupersonicEngine --hidden --fullscreen stays 1" 1 "cannot both be given" -        no  "$ENG" --hidden --fullscreen --frames 5
    row "0 SupersonicEngine --headless runs the same" 0 -  "result=ok"                       yes "$ENG" --headless --scene "$SCENE" --frames 60
    # A headless run opens no file of its own, and the engine's log (`supersonic.log` beside the executable) is opened by the line AFTER the branch: a copy of the engine in a
    # folder of its own is run headless, and the folder must hold no log afterwards (found when the branch placed after the log sink was caught by no row at all: E12).
    mkdir -p "$T/eng" && cp "$ENG" "$T/eng/SupersonicEngine"
    ${STOPPER[@]+"${STOPPER[@]}"} "$T/eng/SupersonicEngine" --headless --scene "$SCENE" --frames 5 > /dev/null 2>&1; ecode=$?
    if [ $ecode = 0 ] && [ ! -e "$T/eng/supersonic.log" ]; then
        echo "PASS  0 SupersonicEngine --headless writes no log file beside the executable"
    else
        echo "FAIL  0 SupersonicEngine --headless writes no log file beside the executable: exit $ecode, log file there: $([ -e "$T/eng/supersonic.log" ] && echo yes || echo no)"
        fails=$((fails + 1))
    fi
fi
echo
if [ $fails -eq 0 ]; then echo "every row of the exit-code table held."; else echo "$fails row(s) FAILED."; fi
exit $(( fails > 0 ? 1 : 0 ))

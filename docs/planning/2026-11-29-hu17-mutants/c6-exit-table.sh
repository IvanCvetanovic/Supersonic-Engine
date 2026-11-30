#!/usr/bin/env bash
#
# The rows of a headless run's exit-code table, read off REAL PROCESSES (HU17, C6). Not a standing gate (C7 owns `tools/check.sh headless`): it is what the stage's
# proof runs and its mutants used, kept so that the owner can re-run it, and so that a mutant no unit case catches (a status the mains return) has something that can.
#
#   docs/planning/2026-11-29-hu17-mutants/c6-exit-table.sh <build tree> [--engine]
#
# <build tree> holds SupersonicHeadless and tests/headless_probe_host; with --engine, SupersonicEngine too (it needs the Vulkan loader to START, and no display).
# Run from the repository root (the scenes resolve against it). Prints one PASS or FAIL line per row and exits non-zero if any row failed.
set -uo pipefail
B="${1:?usage: c6-exit-table.sh <build tree> [--engine]}"
ENGINE=0; [ "${2:-}" = "--engine" ] && ENGINE=1
T="$(mktemp -d "${TMPDIR:-/tmp}/c6-exit-table.XXXXXX")"
trap 'rm -rf "$T"' EXIT
HEADLESS="$B/SupersonicHeadless"
PROBE="$B/tests/headless_probe_host"
SCENE=assets/scenes/MainScene.scene
fails=0

# row <label> <expected exit> <stderr must contain, or -> <stdout must contain, or -> <result line expected: yes|no> <command...>
row() {
    local label="$1" want="$2" err="$3" out="$4" line="$5"; shift 5
    "$@" > "$T/out.txt" 2> "$T/err.txt"; local code=$?
    local ok=1 why=""
    [ "$code" = "$want" ] || { ok=0; why="$why exit $code (wanted $want);"; }
    if [ "$err" != "-" ] && ! grep -qF -- "$err" "$T/err.txt"; then ok=0; why="$why stderr lacks '$err';"; fi
    if [ "$out" != "-" ] && ! grep -qF -- "$out" "$T/out.txt"; then ok=0; why="$why stdout lacks '$out';"; fi
    local has=no; grep -q '^\[Headless\] scene=' "$T/out.txt" && has=yes
    [ "$line" = "-" ] || [ "$line" = "$has" ] || { ok=0; why="$why result line: $has (wanted $line);"; }
    if [ $ok = 1 ]; then echo "PASS  $label"; else echo "FAIL  $label:$why"; fails=$((fails + 1)); fi
}

"$HEADLESS" --scene "$SCENE" --frames 180 --record "$T/rec.replay" > /dev/null 2>&1
awk '$1=="checkpoint" && $2==180 {print "checkpoint 180 deadbeefdeadbeef"; next} {print}' "$T/rec.replay" > "$T/bad.replay"
"$HEADLESS" --scene "$SCENE" --frames 1 --fixed-step 0.001 --record "$T/zero.replay" > /dev/null 2>&1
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
    "$T/eng/SupersonicEngine" --headless --scene "$SCENE" --frames 5 > /dev/null 2>&1; ecode=$?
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

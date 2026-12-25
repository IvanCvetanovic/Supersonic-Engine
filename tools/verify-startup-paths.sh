#!/usr/bin/env bash
#
# THE TWO STARTUP PATHS NO OTHER GATE HOLDS (HU17, C5's X109 and X111; a standing gate since C7).
#
#   tools/verify-startup-paths.sh --exe <SupersonicEngine> [--headless-exe <SupersonicHeadless>]
#
# C5 moved the constructor's startup (the scene load, the manager adopting it, Play) out of SupersonicApp into LoadStartupWorld, and its mutants showed two paths of it
# that nothing ran: every launch of every script, the corpus and the fixtures passes `--scene` and a scene that EXISTS. So an edit that handed the load `--scene`'s path
# and not the manifest's (X109) left a game whose scene is named only by `game.manifest` starting in an empty world, and an edit that made the constructor act on the load's
# answer (X111) turned a scene that did not load, which the app logs and goes on from ("Falling back to the built-in scene."), into a thrown exception and exit 1.
# Neither was in the corpus (the corpus file and its base are frozen), so they are held here, by the lines and the exit status the UNMODIFIED app printed, measured once on
# the OLD binary (/home/user/hu17-base/old-tree/SupersonicEngine, md5 7302532049baeddec8824eb9082c4177, the S9 tip's engine) before any src/ change moved:
#
#   P1 (X109)  a packaged game whose game.manifest says "StartupScene": "assets/scenes/MainScene.scene" and NO --scene, `--hidden --frames 5 --fixed-step`:
#              exit 0; "[GameRuntime] Running as a packaged game: t (assets/scenes/MainScene.scene)."; "[SupersonicApp] Loaded 18 entities from assets/scenes/MainScene.scene.";
#              "[PlayMode] Entering play mode (scene snapshotted)."; no "Falling back".
#   P2 (X111)  the same game and `--scene tests/smoke/there_is_no_such_scene.scene`: exit 0; "[SupersonicApp] No scene file at tests/smoke/there_is_no_such_scene.scene.";
#              "[SupersonicApp] Falling back to the built-in scene."; "[PlayMode] Entering play mode (scene snapshotted)."; no "Loaded N entities from".
#   P3         the manifest naming the missing scene itself, no --scene: the same as P2, with the manifest's name in the GameRuntime line and in "No scene file at".
#
# With --headless-exe (SupersonicHeadless), which has no window and no fallback: P4 is P1 through it (exit 0, the same "Loaded 18 entities" line, a `[Headless] scene=assets/scenes/
# MainScene.scene ... result=ok` line) and P5 is P2 through it: a scene that does not load is REFUSED, exit 2, "[Headless] the scene did not load", with no result line. The log
# above the refusal still holds the shared startup's own lines ("No scene file at", "Falling back to the built-in scene.", "Entering play mode": LoadStartupWorld is one function
# for both programs, and says what it did before the host reads its answer), which is why they are not asserted absent. That the two programs differ in the status is by design
# (a headless run has nobody to look at the built-in scene), and is asserted so that it stays what it is.
#
# THE CONTROLS, which must FAIL or the gate is reported broken (a gate that cannot fail is the failure this repository has shipped before):
#   (1) a manifest that names ANOTHER scene (RandomWalk.scene) must fail P1's check: its "Loaded 18 entities from assets/scenes/MainScene.scene." is not there;
#   (2) a missing scene that does not log the fallback, in the form of a scene that EXISTS given to P2's check, must fail it;
#   (3) a stand-in engine that prints P1's lines and exits 1 must fail P1's check on the status, and one that prints nothing and exits 0 must fail it on the lines.
#
# Needs somewhere to open a window for P1 to P3 (a display, or xvfb-run: it wraps the engine in xvfb-run when there is none); without one they say NOT CHECKED and exit 77, after
# the headless cases (which need none) have run. Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
HEADLESS=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --headless-exe) HEADLESS="${2:?--headless-exe needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-startup-paths.sh --exe <SupersonicEngine> [--headless-exe <SupersonicHeadless>]" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
if [ -n "$HEADLESS" ]; then
    [ -f "$HEADLESS" ] || { echo "$HEADLESS is not a file" >&2; exit 2; }
    HEADLESS="$(cd "$(dirname "$HEADLESS")" && pwd)/$(basename "$HEADLESS")"
fi
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/startup-paths.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

MAIN=assets/scenes/MainScene.scene
MISSING=tests/smoke/there_is_no_such_scene.scene
FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# A limit on every program started here: `timeout` is GNU coreutils, which macOS lacks (Homebrew's coreutils call it gtimeout). Without either the programs run unlimited, and the script
# says so, where it used to call a `timeout` that was not there and read every case as exit 127.
STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 120)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 120)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

# A window needs a display; with none, xvfb-run supplies one, and with neither the windowed cases are NOT CHECKED.
RUNNER=()
WINDOWED=1
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset"); else WINDOWED=0; fi
fi

# game_dir <name> <program> <startup scene or ->: a folder with a COPY of the program, the plugin beside it and a game.manifest, so the copy starts as a packaged game.
game_dir() {
    local d="$WORK/$1" program="$2" scene="$3" lib
    mkdir -p "$d"; cp "$program" "$d/"
    for lib in "$(dirname "$program")"/*.so "$(dirname "$program")"/*.dll "$(dirname "$program")"/*.dylib "$(dirname "$program")"/../GameScripts.so; do [ -f "$lib" ] && cp "$lib" "$d/"; done
    if [ "$scene" = "-" ]; then printf '{"Game": true, "Title": "t"}\n' > "$d/game.manifest"
    else printf '{"Game": true, "Title": "t", "StartupScene": "%s"}\n' "$scene" > "$d/game.manifest"; fi
    printf '%s' "$d"
}

# run_windowed <dir> <program name> <args...>: from the repository root, output in <dir>/out.txt (stdout and stderr), the status in RUN_CODE.
RUN_CODE=0
run_windowed() {
    local d="$1" program="$2"; shift 2
    ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$d/$program" --hidden --frames 5 --fixed-step --window 320x180 "$@" > "$d/out.txt" 2>&1
    RUN_CODE=$?
}
run_headless() {
    local d="$1" program="$2"; shift 2
    ${STOPPER[@]+"${STOPPER[@]}"} "$d/$program" --frames 5 --window 320x180 "$@" > "$d/out.txt" 2>&1
    RUN_CODE=$?
}

# The checks, as functions of a run (a folder holding out.txt, and the status): each prints what is wrong and returns 1, or returns 0.
has_line() { grep -qF -- "$2" "$1/out.txt"; }
check_p1() {   # <dir> <status> <scene the manifest names>
    local d="$1" code="$2" scene="$3" bad=0
    [ "$code" -eq 0 ] || { echo "exit $code, the unmodified app exited 0"; bad=1; }
    has_line "$d" "[GameRuntime] Running as a packaged game: t ($scene)." || { echo "no \"[GameRuntime] Running as a packaged game: t ($scene).\""; bad=1; }
    has_line "$d" "[SupersonicApp] Loaded 18 entities from $MAIN." || { echo "no \"[SupersonicApp] Loaded 18 entities from $MAIN.\": a game whose scene is named only by game.manifest did not start in it"; bad=1; }
    has_line "$d" "[PlayMode] Entering play mode (scene snapshotted)." || { echo "no \"[PlayMode] Entering play mode (scene snapshotted).\""; bad=1; }
    if has_line "$d" "Falling back to the built-in scene."; then echo "\"Falling back to the built-in scene.\" was logged for a scene that exists"; bad=1; fi
    return $bad
}
check_p2() {   # <dir> <status> <the missing scene's name> <the scene the GameRuntime line names>
    local d="$1" code="$2" missing="$3" named="$4" bad=0
    [ "$code" -eq 0 ] || { echo "exit $code, the unmodified app exited 0 (a scene that does not load is logged and the run goes on)"; bad=1; }
    has_line "$d" "[GameRuntime] Running as a packaged game: t ($named)." || { echo "no \"[GameRuntime] Running as a packaged game: t ($named).\""; bad=1; }
    has_line "$d" "[SupersonicApp] No scene file at $missing." || { echo "no \"[SupersonicApp] No scene file at $missing.\""; bad=1; }
    has_line "$d" "[SupersonicApp] Falling back to the built-in scene." || { echo "no \"[SupersonicApp] Falling back to the built-in scene.\": the fallback was not logged"; bad=1; }
    has_line "$d" "[PlayMode] Entering play mode (scene snapshotted)." || { echo "no \"[PlayMode] Entering play mode (scene snapshotted).\": the run did not go on to Play"; bad=1; }
    if grep -qE '\[SupersonicApp\] Loaded [0-9]+ entities from' "$d/out.txt"; then echo "a \"Loaded N entities from\" line for a scene that is not there"; bad=1; fi
    return $bad
}
check_p4() {   # <dir> <status>
    local d="$1" code="$2" bad=0
    [ "$code" -eq 0 ] || { echo "exit $code, a headless run of a scene named only by the manifest exits 0"; bad=1; }
    has_line "$d" "[SupersonicApp] Loaded 18 entities from $MAIN." || { echo "no \"[SupersonicApp] Loaded 18 entities from $MAIN.\""; bad=1; }
    grep -qE "^\[Headless\] scene=$MAIN step=.* result=ok" "$d/out.txt" || { echo "no \"[Headless] scene=$MAIN ... result=ok\" line"; bad=1; }
    return $bad
}
check_p5() {   # <dir> <status>
    local d="$1" code="$2" bad=0
    [ "$code" -eq 2 ] || { echo "exit $code, a headless run of a scene that does not load is refused with exit 2 (the windowed app falls back and goes on: by design)"; bad=1; }
    has_line "$d" "[Headless] the scene did not load" || { echo "no \"[Headless] the scene did not load\""; bad=1; }
    if grep -q '^\[Headless\] scene=' "$d/out.txt"; then echo "a refused headless run printed a result line"; bad=1; fi
    return $bad
}

# ---- the windowed cases and their controls --------------------------------------------------------------------------------------------------
if [ "$WINDOWED" -eq 1 ]; then
    program="$(basename "$EXE")"

    echo "Control (1): a manifest that names another scene must fail P1's check."
    d="$(game_dir ctl1 "$EXE" assets/scenes/RandomWalk.scene)"
    run_windowed "$d" "$program"
    if out="$(check_p1 "$d" "$RUN_CODE" assets/scenes/RandomWalk.scene)"; then broken "(1) a manifest naming RandomWalk.scene passed P1's check, which looks for the 18 entities of MainScene"
    else echo "  held: the manifest naming RandomWalk.scene fails it ($(printf '%s' "$out" | head -n 1 | cut -c1-110))"; fi

    echo "Control (2): a scene that exists, given to P2's check, must fail it (no fallback logged)."
    d="$(game_dir ctl2 "$EXE" "$MAIN")"
    run_windowed "$d" "$program" --scene "$MAIN"
    if out="$(check_p2 "$d" "$RUN_CODE" "$MAIN" "$MAIN")"; then broken "(2) a scene that exists passed P2's check"
    else echo "  held: a scene that exists fails it ($(printf '%s' "$out" | head -n 1 | cut -c1-110))"; fi

    echo "Control (3): a stand-in that prints the right lines and exits 1, and one that prints nothing and exits 0, must fail P1's check."
    d="$WORK/ctl3"; mkdir -p "$d"
    printf '%s\n' "[GameRuntime] Running as a packaged game: t ($MAIN)." "[SupersonicApp] Loaded 18 entities from $MAIN." "[PlayMode] Entering play mode (scene snapshotted)." > "$d/out.txt"
    if check_p1 "$d" 1 "$MAIN" >/dev/null; then broken "(3) the right lines with exit 1 passed P1's check"; else echo "  held: the right lines with exit 1 fail it"; fi
    if check_p1 "$d" 0 "$MAIN" >/dev/null; then echo "  held: the same lines with exit 0 pass it (the stand-in is a faithful P1)"; else broken "(3) the lines of the unmodified app were refused with exit 0"; fi
    : > "$d/out.txt"
    if check_p1 "$d" 0 "$MAIN" >/dev/null; then broken "(3) no output with exit 0 passed P1's check"; else echo "  held: no output with exit 0 fails it"; fi

    if [ "$BROKEN" -ne 0 ]; then echo "startup paths: CONTROL BROKEN (above): nothing below proves anything." >&2; exit 1; fi

    echo "P1 (X109): a packaged game whose scene is named only by game.manifest, no --scene."
    d="$(game_dir p1 "$EXE" "$MAIN")"
    run_windowed "$d" "$program"
    if out="$(check_p1 "$d" "$RUN_CODE" "$MAIN")"; then echo "  held: exit 0, \"Loaded 18 entities from $MAIN.\", Play entered, no fallback"
    else fail "P1: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 6 "$d/out.txt" >&2; fi

    echo "P2 (X111): --scene naming a scene that is not there."
    d="$(game_dir p2 "$EXE" "$MAIN")"
    run_windowed "$d" "$program" --scene "$MISSING"
    if out="$(check_p2 "$d" "$RUN_CODE" "$MISSING" "$MAIN")"; then echo "  held: exit 0, \"No scene file at $MISSING.\", \"Falling back to the built-in scene.\", Play entered"
    else fail "P2: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 6 "$d/out.txt" >&2; fi

    echo "P3: the manifest names the missing scene itself, no --scene."
    d="$(game_dir p3 "$EXE" "$MISSING")"
    run_windowed "$d" "$program"
    if out="$(check_p2 "$d" "$RUN_CODE" "$MISSING" "$MISSING")"; then echo "  held: the same lines and exit 0, with the manifest's scene in them"
    else fail "P3: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 6 "$d/out.txt" >&2; fi
else
    echo "NOT CHECKED: P1 to P3 and their controls need somewhere to open a window (no DISPLAY and no xvfb-run). This is not a pass."
fi

# ---- the headless cases ---------------------------------------------------------------------------------------------------------------------
if [ -n "$HEADLESS" ]; then
    hprogram="$(basename "$HEADLESS")"
    echo "P4: SupersonicHeadless, a game whose scene is named only by game.manifest."
    d="$(game_dir p4 "$HEADLESS" "$MAIN")"
    run_headless "$d" "$hprogram"
    if out="$(check_p4 "$d" "$RUN_CODE")"; then echo "  held: exit 0, \"Loaded 18 entities from $MAIN.\", result=ok"
    else fail "P4: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 6 "$d/out.txt" >&2; fi
    echo "P5: SupersonicHeadless, --scene naming a scene that is not there: refused, not a fallback."
    d="$(game_dir p5 "$HEADLESS" "$MAIN")"
    run_headless "$d" "$hprogram" --scene "$MISSING"
    if out="$(check_p5 "$d" "$RUN_CODE")"; then echo "  held: exit 2, \"[Headless] the scene did not load\", no result line (the shared startup logged its fallback first)"
    else fail "P5: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 6 "$d/out.txt" >&2; fi
    # their controls: the windowed fallback's lines are not a headless refusal, and a clean run is not one
    d="$WORK/ctl45"; mkdir -p "$d"
    printf '%s\n' "[SupersonicApp] No scene file at $MISSING." "[SupersonicApp] Falling back to the built-in scene." > "$d/out.txt"
    if check_p5 "$d" 0 >/dev/null; then broken "(4) the windowed fallback (exit 0, no refusal) passed P5's check"; else echo "  held: the windowed fallback's lines with exit 0 fail P5's check"; fi
    printf '%s\n' "[SupersonicApp] Loaded 18 entities from $MAIN." "[Headless] scene=$MAIN step=0.0166666675 frames=5 ticks=5 recorded=- hash=0123456789abcdef result=ok" > "$d/out.txt"
    if check_p5 "$d" 0 >/dev/null; then broken "(4) a clean run passed P5's check"; else echo "  held: a clean run fails P5's check"; fi
    if check_p4 "$d" 0 >/dev/null; then :; else broken "(4) the lines of a clean headless run failed P4's check"; fi
    printf '%s\n' "[Headless] the scene did not load" > "$d/out.txt"
    if check_p4 "$d" 2 >/dev/null; then broken "(4) a refusal passed P4's check"; else echo "  held: a refusal fails P4's check"; fi
fi

if [ "$BROKEN" -ne 0 ]; then echo "startup paths: CONTROL BROKEN (above)." >&2; exit 1; fi
if [ "$FAILED" -ne 0 ]; then echo "startup paths: FAILED (above)." >&2; exit 1; fi
if [ "$WINDOWED" -eq 0 ]; then echo "startup paths: the headless cases held; the windowed ones are NOT CHECKED (no window to open). This is not a pass." >&2; exit 77; fi
echo "startup paths: held (the two paths no corpus line runs print the lines and exit with the status the unmodified app did), and every control held."

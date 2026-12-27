#!/usr/bin/env bash
#
# Proves the decode cache's windowed path through a real process (X4, review pass finding 12): `SupersonicApp` switches the cache on for a run that is not --hidden, --replay or
# --headless, registers the installers and calls PrewarmStep once a frame, and every other gate of the repository runs the app with the cache OFF (`--hidden`) or the headless host, which has
# no registries. No suite can construct the app, so only a process shows that the cache on draws what the cache off draws.
#
#   tools/verify-prefetch-host.sh --exe build-check/release/tests/level_change_host
#
#   `level_change_host` (tests/level_change_host.cpp) is the real app with a layer that writes a second level of MainScene's world and a field of cubes with a picture each, asks for it
#   at tick 120, and either prepares it at tick 60 (SUPERSONIC_LEVEL_HOST_PREPARE=1) or not (=0). Each run is a window, 240 frames at --fixed-step, with the last frame written to a PNG.
#   It is run AS A PACKAGED GAME (a copy beside a game.manifest saying "Game": true, from the repository root, as tools/fixtures.py does), because the editor's --screenshot is its viewport
#   PANEL, which the editor's layout makes 115 x 6 pixels here (a 700-byte file that two different scenes would write alike); a game's picture is the scene at the window's size.
#   (1) PREPARED (4 pictures of 64 x 64): exit 0; the layer's Prepare asked for at least 4 decodes; the cache says "N requested, M taken" with M at least 4 and "0 failed decodes held".
#   (2) COLD: exit 0; the cache says "0 requested, 0 taken".
#   (3) the two final frames are the same file, byte for byte: the cache moves which thread decoded and which frame uploaded, never a pixel.
#   Controls that must fail: the same comparison between a PREPARED run of 5 pictures and the COLD run of 4 (it can see a difference); a stand-in that prints (1)'s lines and exits 1;
#   one that prints nothing and exits 0; one that says "0 requested" whatever it is asked (fails (1)); and one that says "4 requested, 4 taken" to the cold run (fails (2)).
#
# Needs a window (a display, or xvfb-run: it wraps the host in xvfb-run when there is none); with neither it says NOT CHECKED and exits 77. Runs from the repository root (the host reads
# assets/scenes/MainScene.scene). About a minute on lavapipe.
# Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-prefetch-host.sh --exe <level_change_host>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/prefetch-host.XXXXXX")"
trap 'rm -rf "$WORK" "level_host_assets_verify"' EXIT

# The packaged copy: the host beside a game.manifest (the plugin is not needed: MainScene runs only the engine's own scripts).
mkdir -p "$WORK/pkg"
SUFFIX=""
case "$EXE" in *.exe|*.EXE) SUFFIX=".exe" ;; esac   # Windows runs a program by its suffix: the copy keeps the one it was given
cp "$EXE" "$WORK/pkg/level_change_host$SUFFIX"
printf '{"Game": true, "Title": "verify-prefetch-host"}\n' > "$WORK/pkg/game.manifest"
GAME_EXE="$WORK/pkg/level_change_host$SUFFIX"

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 300)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 300)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else echo "NOT CHECKED - no DISPLAY and no xvfb-run: the decode cache's windowed path was not run. This is not a pass."; exit 77; fi
fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

RUN_CODE=0
# run <program> <prepare 0|1> <pictures> <out log> <out png>
run() {
    local program="$1" prepare="$2" pictures="$3" out="$4" png="$5" runner=()
    [ "$program" = "$EXE" ] && { program="$GAME_EXE"; runner=(${RUNNER[@]+"${RUNNER[@]}"}); }   # a stand-in opens no window
    SUPERSONIC_LEVEL_HOST_PREPARE="$prepare" SUPERSONIC_LEVEL_HOST_PICTURES="$pictures" SUPERSONIC_LEVEL_HOST_SIZE=64 \
    SUPERSONIC_LEVEL_HOST_PREPARE_AT=60 SUPERSONIC_LEVEL_HOST_LOAD_AT=120 SUPERSONIC_LEVEL_HOST_DIR=level_host_assets_verify \
        ${runner[@]+"${runner[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --scene assets/scenes/MainScene.scene --frames 240 --fixed-step --window 640x360 --screenshot "$png" > "$out" 2>&1
    RUN_CODE=$?
}

# The cache's line: "[LevelHost] decode cache: R requested, T taken (W waited for), M misses, S shared requests, F failed decodes held". cache_field <log> <1 requested | 2 taken | 3 failed>
cache_field() {
    local line re='decode cache: ([0-9]+) requested, ([0-9]+) taken .*, ([0-9]+) failed decodes held'
    line="$(grep -m1 '^\[LevelHost\] decode cache:' "$1")" || return 0
    if [[ $line =~ $re ]]; then echo "${BASH_REMATCH[$2]}"; fi
}

# judge <out log> <exit code> <prepared|cold> <pictures>: prints what is wrong, nothing when it is right
judge() {
    local program_is_stand_in="${JUDGE_STAND_IN:-0}"
    local out="$1" code="$2" mode="$3" pictures="$4" requested taken failed
    [ "$code" -eq 0 ] || echo "exit status $code, not 0"
    [ "$program_is_stand_in" = 1 ] || grep -q '^\[GameRuntime\] Running as a packaged game' "$out" || echo "the host did not start as a packaged game (no [GameRuntime] line): the picture is the editor's"
    requested="$(cache_field "$out" 1)"; taken="$(cache_field "$out" 2)"; failed="$(cache_field "$out" 3)"
    if [ -z "$requested" ]; then echo "no 'decode cache:' line"; return; fi
    if [ "$mode" = "prepared" ]; then
        local asked
        # A Windows build writes CR LF to a redirected stream, and this pattern ends at the end of a line.
        asked="$(tr -d '\r' < "$out" | sed -n 's/^\[LevelHost\] run tick [0-9]*: Prepare: Preparing .*: \([0-9]*\) decode(s) asked for\.$/\1/p' | head -n 1)"
        if [ -z "$asked" ]; then echo "no 'Preparing ...: N decode(s) asked for' line"; elif [ "$asked" -lt "$pictures" ]; then echo "Prepare asked for $asked decodes, fewer than the $pictures pictures"; fi
        [ "$requested" -ge "$pictures" ] || echo "the cache says $requested requested, fewer than the $pictures pictures"
        [ "$taken" -ge "$pictures" ] || echo "the cache says $taken taken, fewer than the $pictures pictures"
        [ "$failed" -eq 0 ] || echo "the cache holds $failed failed decodes"
    else
        [ "$requested" -eq 0 ] && [ "$taken" -eq 0 ] || echo "a cold run says $requested requested and $taken taken, not 0 and 0"
    fi
}

# A stand-in: prints the given lines and exits with the given status, whatever it is asked.
make_stand_in() {
    local path="$1" code="$2"; shift 2
    { echo '#!/usr/bin/env bash'; for line in "$@"; do printf 'echo %q\n' "$line"; done; echo "exit $code"; } > "$path"
    chmod +x "$path"
}

WANT=4
run "$EXE" 1 $WANT "$WORK/prepared.log" "$WORK/prepared.png"; PREPARED_CODE=$RUN_CODE
run "$EXE" 0 $WANT "$WORK/cold.log" "$WORK/cold.png"; COLD_CODE=$RUN_CODE

PROBLEMS="$(judge "$WORK/prepared.log" "$PREPARED_CODE" prepared $WANT)"
[ -z "$PROBLEMS" ] && echo "ok   (1) PREPARED: $(grep -m1 'decode cache:' "$WORK/prepared.log" | sed 's/^\[LevelHost\] //')" || fail "(1) PREPARED: $PROBLEMS"
PROBLEMS="$(judge "$WORK/cold.log" "$COLD_CODE" cold $WANT)"
[ -z "$PROBLEMS" ] && echo "ok   (2) COLD: $(grep -m1 'decode cache:' "$WORK/cold.log" | sed 's/^\[LevelHost\] //')" || fail "(2) COLD: $PROBLEMS"
# A picture of the scene, and not a panel's sliver: the cubes' noise textures make the frame about 100 KB, where the editor's 115 x 6 viewport was 700 bytes.
MIN_PICTURE_BYTES=20000
picture_problem() { if [ ! -f "$1" ]; then echo "no picture"; elif [ "$(wc -c < "$1")" -lt "$MIN_PICTURE_BYTES" ]; then echo "only $(wc -c < "$1") bytes, under $MIN_PICTURE_BYTES: not a picture of the scene"; fi; }
if [ -f "$WORK/prepared.png" ] && [ -f "$WORK/cold.png" ]; then
    PROBLEMS="$(picture_problem "$WORK/prepared.png")$(picture_problem "$WORK/cold.png")"
    if [ -n "$PROBLEMS" ]; then fail "(3) $PROBLEMS"
    elif cmp -s "$WORK/prepared.png" "$WORK/cold.png"; then echo "ok   (3) the last frame is the same file with the cache on and off ($(wc -c < "$WORK/cold.png") bytes)"
    else fail "(3) the last frame differs between PREPARED and COLD"; fi
else
    fail "(3) a run wrote no picture (prepared: $([ -f "$WORK/prepared.png" ] && echo yes || echo no), cold: $([ -f "$WORK/cold.png" ] && echo yes || echo no))"
fi

# ---- Controls (each must FAIL its check, or the check cannot fail)
run "$EXE" 1 $((WANT + 1)) "$WORK/five.log" "$WORK/five.png"
if [ -f "$WORK/five.png" ] && [ -f "$WORK/cold.png" ] && cmp -s "$WORK/five.png" "$WORK/cold.png"; then broken "(3) a level with five pictures is the same file as one with four: the comparison cannot see a difference"; fi

GOOD_ASKED='[LevelHost] run tick 60: Prepare: Preparing level_host_assets_verify/level2.scene: 10 decode(s) asked for.'
GOOD_CACHE='[LevelHost] decode cache: 10 requested, 5 taken (0 waited for), 6 misses, 3 shared requests, 0 failed decodes held'
make_stand_in "$WORK/exits-1" 1 "$GOOD_ASKED" "$GOOD_CACHE"
make_stand_in "$WORK/silent" 0
make_stand_in "$WORK/never-requests" 0 "$GOOD_ASKED" '[LevelHost] decode cache: 0 requested, 0 taken (0 waited for), 30 misses, 0 shared requests, 0 failed decodes held'
make_stand_in "$WORK/always-requests" 0 '[LevelHost] decode cache: 4 requested, 4 taken (0 waited for), 0 misses, 0 shared requests, 0 failed decodes held'
make_stand_in "$WORK/holds-failures" 0 "$GOOD_ASKED" '[LevelHost] decode cache: 10 requested, 5 taken (0 waited for), 6 misses, 3 shared requests, 2 failed decodes held'
make_stand_in "$WORK/good" 0 "$GOOD_ASKED" "$GOOD_CACHE"
for control in exits-1 silent never-requests holds-failures; do
    run "$WORK/$control" 1 $WANT "$WORK/c.log" "$WORK/c.png"
    [ -n "$(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" prepared $WANT)" ] || broken "(1) the stand-in '$control' passes the PREPARED check"
done
run "$WORK/always-requests" 0 $WANT "$WORK/c.log" "$WORK/c.png"
[ -n "$(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" cold $WANT)" ] || broken "(2) the stand-in 'always-requests' passes the COLD check"
run "$WORK/good" 1 $WANT "$WORK/c.log" "$WORK/c.png"
[ -z "$(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" prepared 4)" ] || broken "(1) the stand-in 'good' fails the PREPARED check: $(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" prepared 4)"
[ -n "$(judge "$WORK/c.log" 0 prepared 4)" ] || broken "(1) a log with no packaged-game line passes the PREPARED check"
head -c 700 /dev/zero > "$WORK/sliver.png"
[ -n "$(picture_problem "$WORK/sliver.png")" ] || broken "(3) a 700-byte file passes as a picture of the scene"
[ -n "$(picture_problem "$WORK/nonexistent.png")" ] || broken "(3) a missing file passes as a picture of the scene"
[ "$BROKEN" -eq 0 ] && echo "ok   controls: five pictures differ from four, a sliver and a missing file are no picture, and five stand-ins fail the checks they should"

[ "$BROKEN" -eq 0 ] || exit 1
[ "$FAILED" -eq 0 ] || exit 1
echo "verify-prefetch-host: the decode cache's windowed path holds"
exit 0

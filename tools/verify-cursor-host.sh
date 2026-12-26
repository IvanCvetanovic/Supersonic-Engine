#!/usr/bin/env bash
#
# Holds the custom cursor in the real app (card HS21): the suite holds the table, the plan and the driver against a fake platform; only a process shows that the platform is
# given the image, that the drawn one lands on the pointer and that the system's pointer goes where it should.
#
#   tools/verify-cursor-host.sh --exe build-bk/tests/cursor_host
#
#   `cursor_host` (tests/cursor_host.cpp) is the real app with a layer that uses a command cursor, warps the pointer into the middle of its window (X11) and prints what the
#   engine reports and what the X server shows there (XFixes). It is run AS A PACKAGED GAME (a copy beside a game.manifest saying "Game": true, from the repository root),
#   so that the game view is the whole window, at 640 x 360 with the UI captured (--screenshot-ui):
#   Every run has the UI ask for a text caret for a dozen frames (ImGui::SetMouseCursor): a game's cursor must not be replaced by it.
#   (1) HARDWARE: the server shows the command's image (32 x 32, hotspot 16,16), it is not in the picture, and handing the cursor back (tick 25) leaves another one.
#   (2) HARDWARE, another command: the server shows that one, not the first.
#   (3) SOFTWARE: the server shows nothing (the pointer is hidden) and the picture has the command drawn at the pointer.
#   (4) CONFINED: the hardware cursor works for a fenced pointer too.  (5) CONFINED SOFTWARE: nothing shown by the server (a blank image, a fenced pointer cannot be
#   hidden) and the command is in the picture.  (6) HIDDEN: a game that asks for no pointer gets none, and nothing is drawn.  (7) NONE: no cursor used, the system's.
#   No run may log that something else changed the cursor mode behind the engine's back.
#   Controls that must fail: each check against another run's log or picture, a picture that is missing, and stand-ins that exit 1 or print nothing.
#
# Needs xvfb-run (preferred, so that the warp moves nobody's pointer) or a display, python3 and an X server with XFixes; without them it says NOT CHECKED and exits 77. About
# a minute and a half on lavapipe.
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
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-cursor-host.sh --exe <cursor_host>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

command -v python3 >/dev/null 2>&1 || { echo "NOT CHECKED - no python3: the pictures cannot be read. This is not a pass."; exit 77; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/cursor-host.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/pkg"
cp "$EXE" "$WORK/pkg/cursor_host"
printf '{"Game": true, "Title": "verify-cursor-host"}\n' > "$WORK/pkg/game.manifest"
GAME_EXE="$WORK/pkg/cursor_host"

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 300)
else echo "note: no timeout(1) here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
elif [ -z "${DISPLAY:-}" ]; then echo "NOT CHECKED - no xvfb-run and no DISPLAY: the cursor was not looked at. This is not a pass."; exit 77; fi

# The command drawn at a pointer: its middle dot, a point of its ring and a tick above (tests/test_mousecursors.cpp holds the art), in attack red.
cat > "$WORK/red.py" <<'EOF'
import importlib.util, sys
spec = importlib.util.spec_from_file_location('fixtures', sys.argv[1])
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)
width, height, rows = fixtures.decode_png(open(sys.argv[2], 'rb').read())
px, py = int(sys.argv[3]), int(sys.argv[4])
points = [(px, py), (px - 10, py), (px, py - 12)]
red = [(240, 70, 50)] * len(points)
found = [tuple(rows[y][4 * x:4 * x + 3]) for x, y in points]
print('yes' if found == red else 'no')
EOF

# drawn <png> <pointer x,y>: yes where the command is drawn at the pointer, no where it is not, "unread" where there is no picture to read
drawn() {
    [ -f "$1" ] || { echo unread; return; }
    python3 -I "$WORK/red.py" "$PWD/tools/fixtures.py" "$1" "${2%,*}" "${2#*,}" 2>/dev/null || echo unread
}

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

RUN_CODE=0
# run <program> <mode> <cursor> <release 0|1> <out log> <out png>
run() {
    local program="$1" mode="$2" cursor="$3" release="$4" out="$5" png="$6" runner=()
    [ "$program" = "$EXE" ] && { program="$GAME_EXE"; runner=(${RUNNER[@]+"${RUNNER[@]}"}); }   # a stand-in opens no window
    SUPERSONIC_CURSOR_HOST_MODE="$mode" SUPERSONIC_CURSOR_HOST_CURSOR="$cursor" SUPERSONIC_CURSOR_HOST_RELEASE="$release" \
        ${runner[@]+"${runner[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --scene assets/scenes/MainScene.scene --frames 45 --fixed-step --window 640x360 \
        --screenshot-ui "$png" > "$out" 2>&1
    RUN_CODE=$?
}

# line <log> <shown|released>: the host's line, empty if it printed none
line() { grep -m1 "^\[CursorHost\] $2 " "$1" 2>/dev/null || true; }
# field <line> <name>
field() { local re="(^| )$2=([^ ]*)"; [[ $1 =~ $re ]] && echo "${BASH_REMATCH[2]}"; }

# judge <log> <exit code> <png> <path> <is> <drawn yes|no|-> [released is-not]
# prints what is wrong, nothing when it is right
judge() {
    local out="$1" code="$2" png="$3" path="$4" shows="$5" picture="$6" released="${7:-}"
    local shown
    [ "$code" -eq 0 ] || echo "exit status $code, not 0"
    [ "${JUDGE_STAND_IN:-0}" = 1 ] || grep -q '^\[GameRuntime\] Running as a packaged game' "$out" || echo "the host did not start as a packaged game"
    grep -q 'was changed behind the engine' "$out" && echo "something else changed the cursor mode"
    shown="$(line "$out" shown)"
    if [ -z "$shown" ]; then echo "no 'shown' line"; return; fi
    [ "$(field "$shown" path)" = "$path" ] || echo "path=$(field "$shown" path), not $path"
    [ "$(field "$shown" is)" = "$shows" ] || echo "the server shows $(field "$shown" is), not $shows"
    if [ "$picture" != "-" ]; then
        local got
        got="$(drawn "$png" "$(field "$shown" pointer)")"
        [ "$got" = "$picture" ] || echo "the picture has the command drawn at the pointer: $got, expected $picture"
    fi
    if [ -n "$released" ]; then
        local after
        after="$(line "$out" released)"
        if [ -z "$after" ]; then echo "no 'released' line"; return; fi
        [ "$(field "$after" path)" = "off" ] || echo "after release path=$(field "$after" path), not off"
        [ "$(field "$after" is)" != "$released" ] || echo "after release the server still shows $released"
    fi
}

# check <name> <problems>
check() { if [ -z "$2" ]; then echo "ok   $1"; else fail "$1: $(echo "$2" | tr '\n' ';')"; fi; }

run "$EXE" hardware attack 1 "$WORK/hw.log" "$WORK/hw-released.png"; HW_CODE=$RUN_CODE
if grep -q 'the pointer could not be moved' "$WORK/hw.log" || [ "$(field "$(line "$WORK/hw.log" shown)" is)" = "unread" ]; then
    echo "NOT CHECKED - the X server could not be asked here (no XFixes or no Xlib at run time): the cursor was not looked at. This is not a pass."; exit 77
fi
run "$EXE" hardware attack 0 "$WORK/hw2.log" "$WORK/hw.png"; HW2_CODE=$RUN_CODE
run "$EXE" hardware move 0 "$WORK/move.log" "$WORK/move.png"; MOVE_CODE=$RUN_CODE
run "$EXE" software attack 0 "$WORK/sw.log" "$WORK/sw.png"; SW_CODE=$RUN_CODE
run "$EXE" confined attack 0 "$WORK/cf.log" "$WORK/cf.png"; CF_CODE=$RUN_CODE
run "$EXE" confined-software attack 0 "$WORK/cfsw.log" "$WORK/cfsw.png"; CFSW_CODE=$RUN_CODE
run "$EXE" hidden attack 0 "$WORK/hid.log" "$WORK/hid.png"; HID_CODE=$RUN_CODE
run "$EXE" none attack 0 "$WORK/none.log" "$WORK/none.png"; NONE_CODE=$RUN_CODE

check "(1) hardware: the server shows the command, then the arrow again" "$(judge "$WORK/hw.log" "$HW_CODE" "$WORK/hw-released.png" hardware attack - attack)"
check "(1) hardware: not drawn into the picture" "$(judge "$WORK/hw2.log" "$HW2_CODE" "$WORK/hw.png" hardware attack no)"
check "(2) hardware: another command is another image" "$(judge "$WORK/move.log" "$MOVE_CODE" "$WORK/move.png" hardware move -)"
check "(3) software: the pointer hidden, the command drawn on it" "$(judge "$WORK/sw.log" "$SW_CODE" "$WORK/sw.png" software blank yes)"
check "(4) confined: a fenced pointer with the hardware cursor" "$(judge "$WORK/cf.log" "$CF_CODE" "$WORK/cf.png" hardware attack no)"
check "(5) confined software: a blank image, the command drawn on it" "$(judge "$WORK/cfsw.log" "$CFSW_CODE" "$WORK/cfsw.png" software blank yes)"
check "(6) hidden: no pointer and nothing drawn" "$(judge "$WORK/hid.log" "$HID_CODE" "$WORK/hid.png" off blank no)"
check "(7) no cursor used: the system's, and nothing drawn" "$(judge "$WORK/none.log" "$NONE_CODE" "$WORK/none.png" off other no)"

# ---- Controls (each must FAIL its check, or the check cannot fail)
# Each want is another run's: the check has to see the difference.
[ -n "$(judge "$WORK/none.log" "$NONE_CODE" "$WORK/none.png" hardware attack -)" ] || broken "(1) a run with no cursor passes as the hardware one"
[ -n "$(judge "$WORK/move.log" "$MOVE_CODE" "$WORK/move.png" hardware attack -)" ] || broken "(2) the move cursor passes as the attack one"
[ -n "$(judge "$WORK/sw.log" "$SW_CODE" "$WORK/none.png" software blank yes)" ] || broken "(3) a picture with nothing drawn passes as the drawn cursor"
[ -n "$(judge "$WORK/sw.log" "$SW_CODE" "$WORK/sw.png" software blank no)" ] || broken "(3) a picture with the command drawn passes as one without it"
[ -n "$(judge "$WORK/sw.log" "$SW_CODE" "$WORK/missing.png" software blank yes)" ] || broken "(3) a missing picture passes"
[ -n "$(judge "$WORK/hw2.log" "$HW2_CODE" "$WORK/hw.png" hardware attack no attack)" ] || broken "(1) a run with no release passes as a release"
make_stand_in() {
    local path="$1" code="$2"; shift 2
    { echo '#!/usr/bin/env bash'; for text in "$@"; do printf 'echo %q\n' "$text"; done; echo "exit $code"; } > "$path"
    chmod +x "$path"
}
GOOD='[CursorHost] shown path=hardware pointer=320,180 cursor=32x32 hot=16,16 is=attack'
make_stand_in "$WORK/exits-1" 1 "$GOOD"
make_stand_in "$WORK/silent" 0
make_stand_in "$WORK/fights" 0 "$GOOD" '[Input] The cursor mode was changed behind the engine'"'"'s back: applied normal, found hidden.'
make_stand_in "$WORK/good" 0 "$GOOD"
for control in exits-1 silent fights; do
    run "$WORK/$control" hardware attack 0 "$WORK/c.log" "$WORK/c.png"
    [ -n "$(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" "$WORK/c.png" hardware attack -)" ] || broken "the stand-in '$control' passes"
done
run "$WORK/good" hardware attack 0 "$WORK/c.log" "$WORK/c.png"
[ -z "$(JUDGE_STAND_IN=1 judge "$WORK/c.log" "$RUN_CODE" "$WORK/c.png" hardware attack -)" ] || broken "the stand-in 'good' fails"
[ -n "$(judge "$WORK/c.log" 0 "$WORK/c.png" hardware attack -)" ] || broken "a log with no packaged-game line passes"
[ "$BROKEN" -eq 0 ] && echo "ok   controls: the wrong cursor, the wrong picture, no release and three stand-ins fail the checks they should"

[ "$BROKEN" -eq 0 ] || exit 1
[ "$FAILED" -eq 0 ] || exit 1
echo "verify-cursor-host: the custom cursor holds in the real app"
exit 0

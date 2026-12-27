#!/usr/bin/env bash
#
# THE UI FONT TABLE, THROUGH THE REAL APP (S13, stage 4).
#
#   tools/verify-ui-fonts.sh --exe <SupersonicEngine>
#
# test_uitext holds the table, the faces and the drawing against an ImGui context with no backend, and test_gameruntime and test_launchoptions hold the rule that picks a table
# and the flag. What none of them can run is the app itself: `SupersonicApp`'s constructor loads the table (and a game that lost its fonts must stop there), and
# `VulkanRenderer::NewImGuiFrame` builds the faces into the atlas of a REAL backend, after it exists. This runs the engine, hidden, on tests/fixtures/ui/ui_text.scene (a HUD with
# labels in the default font, a merged Latin + Japanese face, an Arabic face and a Japanese one, and a button and a field in the Japanese face) and reads the swapchain back
# (`--screenshot-ui`: the window as shown, UI included, which `--screenshot` does not hold):
#
# Every picture is a PACKAGED GAME's (a copy of the engine beside a game.manifest, run from the repository root): the editor's window holds its own panels and statistics, which
# differ from run to run, and a game's does not.
#
#   F1  --fonts tests/fixtures/ui/fonts.json: exit 0, "UI fonts: 3 face(s) from .../tests/fixtures/ui/fonts.json.", no "[UIFonts]" error line, a picture written; run TWICE, the two
#       pictures byte for byte equal (the faces are built at the same frame every time).
#   F2  the same without --fonts: the picture DIFFERS from F1's (the control that the faces draw: every label that names a face falls back to the default font), and the log has no
#       "UI fonts:" line.
#   F3  the same game whose manifest says "Fonts": "tests/fixtures/ui/fonts.json" and no flag: the picture is F1's, byte for byte (the manifest key reaches the app).
#   F4  a game whose manifest names a table that is not there: a STARTUP ERROR, a non-zero exit and a line naming the table ("UI fonts (...): ... cannot be opened").
#   F5  a game whose table names a font file that is not there: the same, and the line names the FILE.
#   F6  the editor (not a packaged game) with `--fonts` naming a table that is not there: exit 0, the same words as an ERROR in the log with "those labels use the default font"
#       (its window is not compared).
#   F7  the editor with `--fonts tests/fixtures/ui/fonts.json`: exit 0, the table loaded, no [UIFonts] line.
#
# THE CONTROLS, which must FAIL or the gate is reported broken (a gate that cannot fail is the failure this repository has shipped before): (1) a log with no "UI fonts:" line
# fails F1's check; (2) a log with the line and exit 1 fails it; (3) two pictures that differ fail the equality check and two that are the same pass it (the comparison is a
# function of the md5, shown to see a difference); (4) a stand-in program that prints the lines and exits 0 for F4 fails F4's check on the lines, and one that exits 1 and prints
# nothing fails it too.
#
# What it does NOT hold: that the pictures are RIGHT (the md5s differ and are repeatable; what Arabic and Japanese look like is a person's, in the local handoff), and a real GPU,
# which is the same: lavapipe is a software rasteriser. It needs somewhere to open a window (a display, or xvfb-run, which it wraps the engine in) and a Vulkan device, and says
# NOT CHECKED, exit 77, without a window. Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-ui-fonts.sh --exe <SupersonicEngine>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/ui-fonts.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

TABLE=tests/fixtures/ui/fonts.json
SCENE=tests/fixtures/ui/ui_text.scene
FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 180)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 180)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else echo "NOT CHECKED: the UI fonts need somewhere to open a window (no DISPLAY and no xvfb-run). This is not a pass." >&2; exit 77; fi
fi

md5_of() { if command -v md5sum >/dev/null 2>&1; then md5sum "$1" | cut -d' ' -f1; else md5 -q "$1"; fi; }

# game_dir <name>: a folder with a COPY of the engine (and the plugin beside it) and a game.manifest that says whatever $2 adds (a comma first, or nothing).
game_dir() {
    local d="$WORK/$1" extra="$2" lib
    mkdir -p "$d"; cp "$EXE" "$d/"
    for lib in "$(dirname "$EXE")"/*.so "$(dirname "$EXE")"/*.dll "$(dirname "$EXE")"/*.dylib "$(dirname "$EXE")"/GameScripts.so; do [ -f "$lib" ] && cp "$lib" "$d/"; done
    printf '{"Game": true, "Title": "t", "StartupScene": "%s"%s}\n' "$SCENE" "$extra" > "$d/game.manifest"
    printf '%s' "$d"
}

# run <program> <out dir> <picture name> <args...>: from the repository root; the log is <out dir>/<picture name>.txt, the status in RUN_CODE.
RUN_CODE=0
run() {
    local program="$1" out="$2" name="$3"; shift 3
    mkdir -p "$out"
    ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --frames 12 --fixed-step --window 640x360 --scene "$SCENE" --screenshot-ui "$out/$name.png" "$@" > "$out/$name.txt" 2>&1
    RUN_CODE=$?
}

has_line() { grep -qF -- "$2" "$1"; }
check_f1() {   # <log> <status> <picture>: the table loaded, nothing was said against it, a picture was written
    local log="$1" code="$2" picture="$3" bad=0
    [ "$code" -eq 0 ] || { echo "exit $code"; bad=1; }
    # A Windows build writes CR LF to a redirected stream, and this pattern ends at the end of a line.
    tr -d '\r' < "$log" | grep -qE "UI fonts: 3 face\\(s\\) from (.*/)?tests/fixtures/ui/fonts\\.json\\.\$" || { echo "no \"UI fonts: 3 face(s) from $TABLE.\" (the game folder's asset root may put its path first)"; bad=1; }
    if grep -q '^\[UIFonts\]' "$log"; then echo "a [UIFonts] line: $(grep -m1 '^\[UIFonts\]' "$log" | cut -c1-140)"; bad=1; fi
    [ -s "$picture" ] || { echo "no picture was written"; bad=1; }
    return $bad
}
check_startup_error() {   # <log> <status> <what the line must name>: a game that lost its fonts stops, naming them
    local log="$1" code="$2" names="$3" bad=0
    [ "$code" -ne 0 ] || { echo "exit 0: a packaged game that lost its fonts started"; bad=1; }
    has_line "$log" "UI fonts (" || { echo "no \"UI fonts (\" line"; bad=1; }
    has_line "$log" "$names" || { echo "the line does not name \"$names\""; bad=1; }
    return $bad
}
same_picture() { [ "$(md5_of "$1")" = "$(md5_of "$2")" ]; }

# ---- the controls, which need no engine --------------------------------------------------------------------------------------------------------
echo "Control (1): a log with no UI fonts line must fail F1's check."
d="$WORK/ctl"; mkdir -p "$d"; : > "$d/log.txt"; printf 'x' > "$d/p.png"
if check_f1 "$d/log.txt" 0 "$d/p.png" >/dev/null; then broken "(1) an empty log passed F1's check"; else echo "  held: an empty log fails it"; fi
echo "Control (2): the right line with exit 1, and a [UIFonts] error line, must fail it; the right line with exit 0 passes."
printf 'UI fonts: 3 face(s) from %s.\n' "$TABLE" > "$d/log.txt"
if check_f1 "$d/log.txt" 1 "$d/p.png" >/dev/null; then broken "(2) exit 1 passed F1's check"; else echo "  held: exit 1 fails it"; fi
if check_f1 "$d/log.txt" 0 "$d/p.png" >/dev/null; then echo "  held: the right line with exit 0 passes it (the stand-in is a faithful F1)"; else broken "(2) the right line with exit 0 failed F1's check"; fi
printf '[UIFonts] Face body: cannot be read\n' >> "$d/log.txt"
if check_f1 "$d/log.txt" 0 "$d/p.png" >/dev/null; then broken "(2) a [UIFonts] error line passed F1's check"; else echo "  held: a [UIFonts] error line fails it"; fi
echo "Control (3): the comparison sees a difference."
printf 'a' > "$d/a.png"; printf 'b' > "$d/b.png"; printf 'a' > "$d/c.png"
if same_picture "$d/a.png" "$d/b.png"; then broken "(3) two pictures that differ compared equal"; else echo "  held: two pictures that differ do not compare equal"; fi
if same_picture "$d/a.png" "$d/c.png"; then echo "  held: two that are the same do"; else broken "(3) two equal pictures compared different"; fi
echo "Control (4): F4's check fails a run that started, and a run that stopped without saying why."
printf 'UI fonts (t): the font table has been opened\n' > "$d/log.txt"
if check_startup_error "$d/log.txt" 0 "cannot be opened" >/dev/null; then broken "(4) a started game passed F4's check"; else echo "  held: exit 0 fails it"; fi
: > "$d/log.txt"
if check_startup_error "$d/log.txt" 1 "cannot be opened" >/dev/null; then broken "(4) a silent exit 1 passed F4's check"; else echo "  held: exit 1 with nothing said fails it"; fi
printf 'UI fonts (t): the font table '"'"'t'"'"' cannot be opened\n' > "$d/log.txt"
if check_startup_error "$d/log.txt" 1 "cannot be opened" >/dev/null; then echo "  held: exit 1 and the sentence pass it (the stand-in is a faithful F4)"; else broken "(4) exit 1 and the sentence failed F4's check"; fi
if [ "$BROKEN" -ne 0 ]; then echo "ui fonts: CONTROL BROKEN (above): nothing below proves anything." >&2; exit 1; fi

# ---- the cases ----------------------------------------------------------------------------------------------------------------------------
PROGRAM="$(basename "$EXE")"
echo "F1: a packaged game run with --fonts, twice."
d1="$(game_dir f1 "")"
run "$d1/$PROGRAM" "$d1" a --fonts "$TABLE"
code_a=$RUN_CODE
run "$d1/$PROGRAM" "$d1" b --fonts "$TABLE"
if out="$(check_f1 "$d1/a.txt" "$code_a" "$d1/a.png")" && out2="$(check_f1 "$d1/b.txt" "$RUN_CODE" "$d1/b.png")"; then
    if same_picture "$d1/a.png" "$d1/b.png"; then echo "  held: exit 0, \"UI fonts: 3 face(s) from $TABLE.\", no [UIFonts] line, and two pictures byte for byte equal"
    else fail "F1: the two runs drew different pictures"; fi
else fail "F1: $(printf '%s %s' "${out:-}" "${out2:-}" | tr '\n' ';')"; tail -n 8 "$d1/a.txt" >&2; fi

echo "F2: the same game without --fonts: a different picture, and no table."
d2="$(game_dir f2 "")"
run "$d2/$PROGRAM" "$d2" a
if [ "$RUN_CODE" -ne 0 ] || [ ! -s "$d2/a.png" ]; then fail "F2: exit $RUN_CODE or no picture"; tail -n 8 "$d2/a.txt" >&2
elif has_line "$d2/a.txt" "UI fonts:"; then fail "F2: a run with no table said \"UI fonts:\""
elif [ -s "$d1/a.png" ] && same_picture "$d1/a.png" "$d2/a.png"; then fail "F2: the picture with the table is the picture without it: the faces drew nothing"
else echo "  held: exit 0, no table line, and a picture that is not F1's (the faces draw)"; fi

echo "F3: a game whose game.manifest names the table, and no flag: F1's picture."
d="$(game_dir f3 ", \"Fonts\": \"$TABLE\"")"
run "$d/$PROGRAM" "$d" a
if out="$(check_f1 "$d/a.txt" "$RUN_CODE" "$d/a.png")"; then
    if [ -s "$d1/a.png" ] && same_picture "$d/a.png" "$d1/a.png"; then echo "  held: the manifest's key reached the app, and the picture is F1's"
    else fail "F3: the packaged game's picture is not the one --fonts drew"; fi
else fail "F3: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 8 "$d/a.txt" >&2; fi

echo "F4: a game whose manifest names a table that is not there: a startup error."
d="$(game_dir f4 ", \"Fonts\": \"tests/fixtures/ui/there_is_no_such_table.json\"")"
run "$d/$PROGRAM" "$d" a
if out="$(check_startup_error "$d/a.txt" "$RUN_CODE" "there_is_no_such_table.json")"; then echo "  held: exit $RUN_CODE and a line naming the table"
else fail "F4: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 8 "$d/a.txt" >&2; fi

echo "F5: a game whose table names a font file that is not there: a startup error naming the file."
mkdir -p "$WORK/f5t"
printf '{"Fonts": {"body": ["there_is_no_such_face.ttf"]}}\n' > "$WORK/f5t/fonts.json"
d="$(game_dir f5 ", \"Fonts\": \"$WORK/f5t/fonts.json\"")"
run "$d/$PROGRAM" "$d" a
if out="$(check_startup_error "$d/a.txt" "$RUN_CODE" "there_is_no_such_face.ttf")"; then echo "  held: exit $RUN_CODE and a line naming the file"
else fail "F5: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 8 "$d/a.txt" >&2; fi

echo "F6: the editor, --fonts naming a table that is not there: logged, and the run goes on."
run "$EXE" "$WORK/f6" a --fonts tests/fixtures/ui/there_is_no_such_table.json
if [ "$RUN_CODE" -ne 0 ]; then fail "F6: exit $RUN_CODE: the editor stops for a table that is not there (it logs it and draws the default)"; tail -n 8 "$WORK/f6/a.txt" >&2
elif ! has_line "$WORK/f6/a.txt" "those labels use the default font" || ! has_line "$WORK/f6/a.txt" "there_is_no_such_table.json"; then fail "F6: the log does not say it"; tail -n 8 "$WORK/f6/a.txt" >&2
else echo "  held: exit 0 and the sentence \"those labels use the default font\" naming the table"; fi

echo "F7: the editor with --fonts: the table is loaded."
run "$EXE" "$WORK/f7" a --fonts "$TABLE"
if out="$(check_f1 "$WORK/f7/a.txt" "$RUN_CODE" "$WORK/f7/a.png")"; then echo "  held: exit 0, the table loaded, no [UIFonts] line"
else fail "F7: $(printf '%s' "$out" | tr '\n' ';')"; tail -n 8 "$WORK/f7/a.txt" >&2; fi

if [ "$BROKEN" -ne 0 ]; then echo "ui fonts: CONTROL BROKEN (above)." >&2; exit 1; fi
if [ "$FAILED" -ne 0 ]; then echo "ui fonts: FAILED (above)." >&2; exit 1; fi
echo "ui fonts: held (the table is loaded by the app, built into the atlas of a real backend, drawn, and a game that lost its fonts stops naming them), and every control held."

#!/usr/bin/env bash
#
# Holds that a picture taken from the editor is of the scene as it is. A --frames run that is not a packaged game rewrites
# materials half way through (SupersonicApp's mid-run self-check: two made half transparent, one made emissive), so that the
# blended pass and the bright pass run under validation. A run that takes a picture must leave the materials alone, or the
# picture is of a scene nobody authored: one cream cube and two translucent objects with the editor's grid through them.
# The rule is LaunchOptions::restylesMaterialsForSelfCheck (test_launchoptions); no suite can construct the app, so this
# holds the app's use of it.
#
#   tools/verify-capture-scene.sh --exe build-check/release/SupersonicEngine
#
# Every run is the editor on tests/fixtures/spot_shadow.scene (nothing in it moves), in a scratch project folder (links to
# assets and tests, so the checkout's imgui.ini and logs are neither read nor touched).
#
#   (1) 12 frames, every one captured: exit 0, the half-way point was reached (the self-check's own line), no material was
#       rewritten, and frame 12 is byte for byte frame 5 (the viewport has settled by then, and the half-way point is 6).
#   (2) 12 frames with --screenshot-ui alone: no material was rewritten either. (That picture holds the frame time in the
#       statistics overlay, so it is not compared.)
#   (3) 12 frames with no picture: the materials ARE rewritten, so the validation runs keep what the self-check is for.
#   Controls that must fail: stand-ins that exit 1, that do nothing, that rewrite whatever they are asked for, that never
#   rewrite, and that change the picture half way.
#
# Needs a window (a display, or xvfb-run: it wraps the engine in xvfb-run when there is none); with neither it says NOT
# CHECKED and exits 77.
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
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-capture-scene.sh --exe <SupersonicEngine>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."
ROOT="$(pwd)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/capture-scene.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

FRAMES=12
BEFORE=5
# The smallest a picture of this scene could honestly be: the measured one is several times this.
LEAST_BYTES=10000

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 600)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 600)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else echo "NOT CHECKED - no DISPLAY and no xvfb-run: a picture from the editor was not checked against the engine. This is not a pass."; exit 77; fi
fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# A fresh project folder per case, with no imgui.ini: the editor's default layout.
PROJECT="$WORK/project"
fresh_project() {
    rm -rf "$PROJECT"; mkdir -p "$PROJECT"
    local name
    for name in assets tests; do [ -e "$ROOT/$name" ] && ln -s "$ROOT/$name" "$PROJECT/$name"; done
}

# run_editor <program> <log> [capture flags...]: sets CODE.
run_editor() {
    local program="$1" log="$2"
    shift 2
    fresh_project
    (cd "$PROJECT" && ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --no-audio --frames "$FRAMES" \
        --fixed-step --window 1280x720 --scene tests/fixtures/spot_shadow.scene "$@") > "$log" 2>&1
    CODE=$?
}

reached() { grep -qF '[SelfCheck] Mid-run invalidate' "$1"; }
rewrote_any() { grep -qE '\[SelfCheck\] (Marked|Set) [0-9]+ material' "$1"; }
rewrote_both() { grep -qF '[SelfCheck] Marked 2 material(s) transparent' "$1" && grep -qF '[SelfCheck] Set 1 material(s) emissive' "$1"; }

# Each verdict prints what is wrong, nothing when it is right.
verdict_every_frame() {
    local program="$1" log="$2" bad="" shots="$WORK/shots"
    rm -rf "$shots"; mkdir -p "$shots"
    run_editor "$program" "$log" --screenshot "$shots/s.png" --screenshot-every 1
    [ "$CODE" = "0" ] || bad="$bad exit status $CODE (wanted 0);"
    reached "$log" || bad="$bad the half-way point was never reached;"
    ! rewrote_any "$log" || bad="$bad materials were rewritten in a run that takes a picture;"
    local before="$shots/s_f$BEFORE.png" settled="$shots/s_f$((BEFORE - 1)).png" last="$shots/s_f$FRAMES.png"
    if [ -f "$before" ] && [ -f "$settled" ] && [ -f "$last" ]; then
        [ "$(wc -c < "$before")" -ge "$LEAST_BYTES" ] || bad="$bad frame $BEFORE is too small to be a picture;"
        cmp -s "$settled" "$before" || bad="$bad the viewport had not settled by frame $BEFORE;"
        cmp -s "$before" "$last" || bad="$bad frame $FRAMES is not frame $BEFORE: the picture changed half way;"
    else
        bad="$bad a frame was not written;"
    fi
    printf '%s' "$bad"
}

verdict_ui_only() {
    local program="$1" log="$2" bad=""
    run_editor "$program" "$log" --screenshot-ui "$WORK/ui.png"
    [ "$CODE" = "0" ] || bad="$bad exit status $CODE (wanted 0);"
    reached "$log" || bad="$bad the half-way point was never reached;"
    ! rewrote_any "$log" || bad="$bad materials were rewritten in a run that takes a picture of the window;"
    printf '%s' "$bad"
}

verdict_no_picture() {
    local program="$1" log="$2" bad=""
    run_editor "$program" "$log"
    [ "$CODE" = "0" ] || bad="$bad exit status $CODE (wanted 0);"
    reached "$log" || bad="$bad the half-way point was never reached;"
    rewrote_both "$log" || bad="$bad the self-check no longer rewrites materials in a run with no picture;"
    printf '%s' "$bad"
}

# ---- the controls, first: stand-ins that each verdict must refuse --------------------------------------------------------------------------------------------
stand_in() { # <name> <body...>
    local path="$WORK/$1"
    shift
    { echo '#!/usr/bin/env bash'; printf '%s\n' "$@"; } > "$path"
    chmod +x "$path"
    printf '%s' "$path"
}
# Writes what a --screenshot-every run owes, frames 1 to 12, 20 000 bytes each; from frame $1 on, other bytes.
WRITE_FRAMES='out=""; while [ "$#" -gt 0 ]; do [ "$1" = "--screenshot" ] && out="${2%.png}"; shift; done
if [ -n "$out" ]; then for f in 1 2 3 4 5 6 7 8 9 10 11 12; do c=a; [ "$f" -ge "${CHANGE_AT:-99}" ] && c=b; head -c 20000 /dev/zero | tr "\0" "$c" > "${out}_f$f.png"; done; fi'
REACHED='echo "[SelfCheck] Mid-run invalidate: texture=absent, mesh=dropped"'
REWRITE='echo "[SelfCheck] Marked 2 material(s) transparent"; echo "[SelfCheck] Set 1 material(s) emissive above 1.0."'

good="$(stand_in good "$REACHED" "$WRITE_FRAMES")"
exits="$(stand_in exits "$REACHED" "$WRITE_FRAMES" 'exit 1')"
silent="$(stand_in silent 'exit 0')"
rewriter="$(stand_in rewriter "$REACHED" "$REWRITE" "$WRITE_FRAMES")"
changer="$(stand_in changer "$REACHED" 'CHANGE_AT=6' "$WRITE_FRAMES")"

[ -z "$(verdict_every_frame "$good" "$WORK/c.log")" ] || broken "a program that does everything right is refused"
[ -n "$(verdict_every_frame "$exits" "$WORK/c.log")" ] || broken "an exit status of 1 passes"
[ -n "$(verdict_every_frame "$silent" "$WORK/c.log")" ] || broken "a program that writes nothing passes"
[ -n "$(verdict_every_frame "$rewriter" "$WORK/c.log")" ] || broken "a program that rewrites materials in a capture passes"
[ -n "$(verdict_every_frame "$changer" "$WORK/c.log")" ] || broken "a picture that changes half way passes"
[ -n "$(verdict_ui_only "$rewriter" "$WORK/c.log")" ] || broken "a program that rewrites materials in a --screenshot-ui run passes"
[ -n "$(verdict_no_picture "$good" "$WORK/c.log")" ] || broken "a self-check that rewrites nothing passes"

if [ "$BROKEN" != "0" ]; then echo "a control is broken: nothing below was checked" >&2; exit 1; fi

# ---- the engine --------------------------------------------------------------------------------------------------------------------------------------------
report() { # <what> <verdict> <log>
    if [ -z "$2" ]; then echo "PASS $1"; else fail "$1:$2"; grep -E 'SelfCheck|ERROR|rror' "$3" | head -12 >&2; fi
}
report "every frame of an editor capture is the scene as it is" "$(verdict_every_frame "$EXE" "$WORK/every.log")" "$WORK/every.log"
report "a capture of the window leaves the materials alone" "$(verdict_ui_only "$EXE" "$WORK/ui.log")" "$WORK/ui.log"
report "a run with no picture still exercises the blended and bright passes" "$(verdict_no_picture "$EXE" "$WORK/none.log")" "$WORK/none.log"

[ "$FAILED" = "0" ] || exit 1
echo "A picture taken from the editor is of the scene as it is."

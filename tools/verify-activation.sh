#!/usr/bin/env bash
#
# Proves that a switched-off subtree is ABSENT, in the picture: the same scene with the subtree inactive and with the
# subtree deleted writes the same PNG, byte for byte.
#
# Card S5 makes "inactive" mean "not there" to every system that draws entities, and most of those sites cannot be reached by a
# unit test because they need a renderer: the draw gather, the shadow casters, the scene bounds the cascades are fitted to, the
# probe slots, the camera and the ambient light. They are in the PICTURE when they are wrong, so this renders three scenes of
# tests/smoke with the engine and compares them:
#
#   activation_inactive.scene   a lit scene with a subtree whose root carries "Active": false
#   activation_deleted.scene    the same scene with the subtree not there at all
#   activation_active.scene     the same scene with the subtree switched ON (the control)
#
# The subtree holds a sphere (the main draw), a big wall that casts a shadow (the shadow pass and the bounds), a red point light
# (the light selection), a reflection probe over two of the visible spheres (the probe slot rule: an inactive probe must not claim a
# slot or light them) and a second camera flagged primary and created LAST (the primary camera rule: it is the first one EnTT
# finds when nothing skips it).
#
# THREE STEPS, AND THE THIRD IS THE ONE THAT MATTERS.
#
#   1. inactive and deleted must write the SAME picture.
#   2. the same run twice must write the same picture (so step 1 compared something that is repeatable, not two lucky draws).
#   3. the control, with the subtree switched ON, must write a DIFFERENT picture from the deleted scene (and from the inactive one).
#
# THREE TRIPLES, each run through those three steps. The first is the subtree above. The review of the card found two things it could
# not reach, so there are two more of the same shape:
#
#   activation_sun_*.scene   a second sun, flagged to cast a shadow (so the ambient light is taken from it while it is on) and with
#                            a strong red sky of its own, switched off / not there / on: an inactive sun must not be the ambient light
#   activation_hud_*.scene   a UI panel with a label and a button under it, switched off / not there / on, compared through
#                            --screenshot-ui, because the HUD is not in --screenshot at all (a HUD pair under --screenshot proves nothing)
#
# Without step 3 this passes on an engine that draws the same blank frame for every scene, and on a flag that does nothing in a
# scene where nothing was in the picture to begin with; it is the same control tools/verify-frames.sh requires of its own second
# step. A picture smaller than 4 KB is refused as blank.
#
# Both runs share one machine and one device, which is what makes a byte comparison fair: nothing here is a golden, and nothing
# is compared across machines. Lavapipe under Xvfb is enough.
#
#   tools/verify-activation.sh --exe build-check/release/SupersonicEngine
#   tools/verify-activation.sh --exe <engine> --frames 30 --window 640x360
#   tools/verify-activation.sh --exe <engine> --selftest        # the script's own controls
#
# Exit status is the verdict: 0 the claim holds, 1 it does not, 77 NOT CHECKED (nowhere to open a window; under
# SUPERSONIC_REQUIRE_DISPLAY=1 that is a failure, as for every step that needs one).

set -euo pipefail

EXE=""
FRAMES=30
WINDOW="640x360"
SELFTEST=0
SCENE_DIR="tests/smoke"

usage() {
    cat <<'USAGE'
usage: tools/verify-activation.sh --exe <engine binary> [--frames <n>] [--window <WxH>] [--selftest]
USAGE
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe)      EXE="${2:?--exe needs a path}"; shift 2 ;;
        --frames)   FRAMES="${2:?--frames needs a count}"; shift 2 ;;
        --window)   WINDOW="${2:?--window needs WxH}"; shift 2 ;;
        --selftest) SELFTEST=1; shift ;;
        -h|--help)  usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

# From the project root: asset paths resolve against the working directory.
cd "$(dirname "${BASH_SOURCE[0]}")/.."

if [ -z "$EXE" ] || [ ! -f "$EXE" ]; then
    echo "No engine binary: pass --exe <path to SupersonicEngine> (build first: cmake --build <tree> --target SupersonicEngine)." >&2
    exit 1
fi
for prefix in activation_ activation_sun_ activation_hud_; do
    for kind in inactive deleted active; do
        if [ ! -f "$SCENE_DIR/$prefix$kind.scene" ]; then
            echo "Missing $SCENE_DIR/$prefix$kind.scene." >&2
            exit 1
        fi
    done
done

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
        echo "No DISPLAY: running the engine under xvfb-run."
    else
        echo "NOT CHECKED: no DISPLAY and no xvfb-run, so the engine has nowhere to open a window." >&2
        if [ "${SUPERSONIC_REQUIRE_DISPLAY:-0}" = "1" ]; then exit 1; fi
        exit 77
    fi
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/supersonic-verify-activation.XXXXXX")"
# shellcheck disable=SC2064  # expand now: the value is fixed for the run
trap "rm -rf '$WORK'" EXIT

# A PACKAGED GAME, as tools/fixtures.py and tools/verify-replay.sh --packaged run it: the picture is the scene at exactly the
# window's size and not the editor's viewport (whose size follows imgui.ini). The manifest cannot live in the build tree: it would
# turn every launch of the editor from there into a game.
PKG="$WORK/packaged"
mkdir -p "$PKG"
cp "$EXE" "$PKG/"
printf '{"Game": true, "Title": "Supersonic verify-activation"}\n' > "$PKG/game.manifest"
GAME="$PKG/$(basename "$EXE")"
PACKAGED_LINE="[GameRuntime] Running as a packaged game"

# One picture: $1 scene file, $2 the PNG to write, $3 the log, $4 "ui" for the window as it is shown, HUD included
# (--screenshot-ui) instead of the composited scene (--screenshot). Returns the engine's exit status through CODE.
CODE=0
render() {
    local scene="$1" picture="$2" log="$3" mode="${4:-scene}" flag="--screenshot"
    if [ "$mode" = "ui" ]; then flag="--screenshot-ui"; fi
    set +e
    ${RUNNER[@]+"${RUNNER[@]}"} "$GAME" --hidden --frames "$FRAMES" --fixed-step --window "$WINDOW" \
        --scene "$scene" "$flag" "$picture" > "$log" 2>&1
    CODE=$?
    set -e
    if ! grep -qF "$PACKAGED_LINE" "$log"; then
        cat "$log"
        echo "FAIL: $scene did not start as a packaged game (no \"$PACKAGED_LINE\" in the log): the manifest was not read." >&2
        exit 1
    fi
    if [ "$CODE" -ne 0 ]; then
        cat "$log"
        echo "FAIL: $scene exited with status $CODE (an error-severity validation message, a crash or a capture it owed and did not write)." >&2
        exit 1
    fi
    if [ ! -s "$picture" ]; then
        echo "FAIL: $scene wrote no picture." >&2
        exit 1
    fi
}

same() { cmp -s "$1" "$2"; }
size_of() { wc -c < "$1" | tr -d ' '; }

report_difference() {
    # cmp prints the first differing byte; the sizes say whether it is one pixel or a different picture.
    echo "  sizes: $(size_of "$1") and $(size_of "$2") bytes; $(cmp "$1" "$2" 2>&1 | head -n 1)"
}

# One triple, in the three steps above. $1 a label for the messages, $2 the scene files' prefix, $3 "scene" or "ui" (what is compared).
triple() {
    local label="$1" prefix="$2" mode="$3"
    local inactive="$SCENE_DIR/${prefix}inactive.scene" deleted="$SCENE_DIR/${prefix}deleted.scene" active="$SCENE_DIR/${prefix}active.scene"
    local key="$prefix"

    echo "[$label] 1/3  Rendering $FRAMES frames at $WINDOW of the subtree switched off and of the subtree deleted ..."
    render "$inactive" "$WORK/${key}inactive.png" "$WORK/${key}inactive.log" "$mode"
    render "$deleted"  "$WORK/${key}deleted.png"  "$WORK/${key}deleted.log"  "$mode"

    # Not a blank frame: a compressed picture of nothing is a few hundred bytes, these scenes are tens of kilobytes.
    for picture in "$WORK/${key}inactive.png" "$WORK/${key}deleted.png"; do
        if [ "$(size_of "$picture")" -lt 4096 ]; then
            echo "FAIL: [$label] $picture is $(size_of "$picture") bytes: a blank frame proves nothing." >&2
            exit 1
        fi
    done

    if ! same "$WORK/${key}inactive.png" "$WORK/${key}deleted.png"; then
        echo "FAIL: [$label] the subtree switched off does not draw what the scene without it draws." >&2
        report_difference "$WORK/${key}inactive.png" "$WORK/${key}deleted.png" >&2
        echo "  Something still honours the entities of the subtree: the main draw, the shadow pass, the scene bounds, a probe slot," >&2
        echo "  the light selection, the primary camera, the ambient light or the UI. Compare the two pictures (keep them with TMPDIR=<dir>)." >&2
        exit 1
    fi
    echo "     identical: $(size_of "$WORK/${key}inactive.png") bytes each."

    echo "[$label] 2/3  Rendering the switched-off scene a second time (the comparison must be repeatable) ..."
    render "$inactive" "$WORK/${key}inactive2.png" "$WORK/${key}inactive2.log" "$mode"
    if ! same "$WORK/${key}inactive.png" "$WORK/${key}inactive2.png"; then
        echo "FAIL: [$label] one scene rendered twice wrote two pictures, so step 1 compared noise, not the flag." >&2
        report_difference "$WORK/${key}inactive.png" "$WORK/${key}inactive2.png" >&2
        exit 1
    fi
    echo "     identical."

    echo "[$label] 3/3  Control: the same subtree switched ON must change the picture ..."
    render "$active" "$WORK/${key}active.png" "$WORK/${key}active.log" "$mode"
    if same "$WORK/${key}active.png" "$WORK/${key}deleted.png" || same "$WORK/${key}active.png" "$WORK/${key}inactive.png"; then
        echo "FAIL: [$label] the subtree switched ON draws the same picture as without it, so nothing of it is in the picture and step 1 proved nothing." >&2
        exit 1
    fi
    echo "     different: $(size_of "$WORK/${key}active.png") bytes against $(size_of "$WORK/${key}deleted.png")."
}

triple "subtree" "activation_"     scene
triple "sun"     "activation_sun_" scene
triple "hud"     "activation_hud_" ui

if [ "$SELFTEST" -eq 1 ]; then
    # The script's own controls: a picture with one byte changed must NOT compare equal, and two pictures must not be the same file.
    cp "$WORK/activation_deleted.png" "$WORK/flipped.png"
    printf '\x00' | dd of="$WORK/flipped.png" bs=1 seek=100 count=1 conv=notrunc 2>/dev/null
    if same "$WORK/flipped.png" "$WORK/activation_deleted.png"; then
        # The byte was already zero: flip to another value.
        printf '\xff' | dd of="$WORK/flipped.png" bs=1 seek=100 count=1 conv=notrunc 2>/dev/null
    fi
    if same "$WORK/flipped.png" "$WORK/activation_deleted.png"; then
        echo "FAIL (selftest): a picture with one byte changed compares equal to the original: the comparison cannot fail." >&2
        exit 1
    fi
    echo "selftest: a picture with one byte changed is told apart from the original."
fi

echo "verify-activation: a switched-off subtree, sun and HUD draw exactly what the scene without them draws; switched on, they do not."
exit 0

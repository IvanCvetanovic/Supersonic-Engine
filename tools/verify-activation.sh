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
for scene in activation_inactive activation_deleted activation_active; do
    if [ ! -f "$SCENE_DIR/$scene.scene" ]; then
        echo "Missing $SCENE_DIR/$scene.scene." >&2
        exit 1
    fi
done

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        RUNNER=(xvfb-run -a)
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

# One picture: $1 scene file, $2 the PNG to write, $3 the log. Returns the engine's exit status through CODE.
CODE=0
render() {
    local scene="$1" picture="$2" log="$3"
    set +e
    ${RUNNER[@]+"${RUNNER[@]}"} "$GAME" --hidden --frames "$FRAMES" --fixed-step --window "$WINDOW" \
        --scene "$scene" --screenshot "$picture" > "$log" 2>&1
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

SCENE_INACTIVE="$SCENE_DIR/activation_inactive.scene"
SCENE_DELETED="$SCENE_DIR/activation_deleted.scene"
SCENE_ACTIVE="$SCENE_DIR/activation_active.scene"

echo "1/3  Rendering $FRAMES frames at $WINDOW of the subtree switched off and of the subtree deleted ..."
render "$SCENE_INACTIVE" "$WORK/inactive.png" "$WORK/inactive.log"
render "$SCENE_DELETED"  "$WORK/deleted.png"  "$WORK/deleted.log"

# Not a blank frame: a compressed picture of nothing is a few hundred bytes, this scene is tens of kilobytes.
for picture in "$WORK/inactive.png" "$WORK/deleted.png"; do
    if [ "$(size_of "$picture")" -lt 4096 ]; then
        echo "FAIL: $picture is $(size_of "$picture") bytes: a blank frame proves nothing." >&2
        exit 1
    fi
done

if ! same "$WORK/inactive.png" "$WORK/deleted.png"; then
    echo "FAIL: the subtree switched off does not draw what the scene without it draws." >&2
    report_difference "$WORK/inactive.png" "$WORK/deleted.png" >&2
    echo "  Something still honours the entities of the subtree: the main draw, the shadow pass, the scene bounds, a probe slot," >&2
    echo "  the light selection or the primary camera. Compare the two pictures (keep them with TMPDIR=<dir>) to see which." >&2
    exit 1
fi
echo "     identical: $(size_of "$WORK/inactive.png") bytes each."

echo "2/3  Rendering the switched-off scene a second time (the comparison must be repeatable) ..."
render "$SCENE_INACTIVE" "$WORK/inactive2.png" "$WORK/inactive2.log"
if ! same "$WORK/inactive.png" "$WORK/inactive2.png"; then
    echo "FAIL: one scene rendered twice wrote two pictures, so step 1 compared noise, not the flag." >&2
    report_difference "$WORK/inactive.png" "$WORK/inactive2.png" >&2
    exit 1
fi
echo "     identical."

echo "3/3  Control: the same subtree switched ON must change the picture ..."
render "$SCENE_ACTIVE" "$WORK/active.png" "$WORK/active.log"
if same "$WORK/active.png" "$WORK/deleted.png" || same "$WORK/active.png" "$WORK/inactive.png"; then
    echo "FAIL: the subtree switched ON draws the same picture as without it, so nothing of it is in the picture and step 1 proved nothing." >&2
    exit 1
fi
echo "     different: $(size_of "$WORK/active.png") bytes against $(size_of "$WORK/deleted.png")."

if [ "$SELFTEST" -eq 1 ]; then
    # The script's own controls: a picture with one byte changed must NOT compare equal, and two pictures must not be the same file.
    cp "$WORK/deleted.png" "$WORK/flipped.png"
    printf '\x00' | dd of="$WORK/flipped.png" bs=1 seek=100 count=1 conv=notrunc 2>/dev/null
    if same "$WORK/flipped.png" "$WORK/deleted.png"; then
        # The byte was already zero: flip to another value.
        printf '\xff' | dd of="$WORK/flipped.png" bs=1 seek=100 count=1 conv=notrunc 2>/dev/null
    fi
    if same "$WORK/flipped.png" "$WORK/deleted.png"; then
        echo "FAIL (selftest): a picture with one byte changed compares equal to the original: the comparison cannot fail." >&2
        exit 1
    fi
    echo "selftest: a picture with one byte changed is told apart from the original."
fi

echo "verify-activation: the switched-off subtree draws exactly what the scene without it draws; switched on, it does not."
exit 0

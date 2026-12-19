#!/bin/bash
# S31 review pass, hand-off V2 (b): a recording of the EDITOR running a scene that reads the viewport, while the scene's own file is touched in a loop.
#
#   bash editor_touch.sh <engine> <scene> <out-prefix> <touch: 0 or 1> [frames]
#
# Runs `<engine> --hidden --frames N --fixed-step --window 1280x720 --scene <copy> --record <out-prefix>.replay` from the repository root, on a COPY of the scene (touching
# the checked-in file would show up in git status). With touch = 1 the copy's time is moved every 0.4 s for as long as the run lasts. Prints the exit status, the checkpoint
# lines of the recording and the most common `view` lines of it.
#
# The scene must be one whose hash reads the viewport (assets/scenes/CameraFollowDemo.scene: its camera rig follows the view). The expectation is that the two recordings,
# `<out>-plain.replay` and `<out>-touched.replay`, are byte for byte equal (`cmp`): before the fix of the review pass the touched one carried a viewport 23 pixels shorter from tick 6
# and different checkpoints at tick 60, 120 and 240, because the open scene's file changing wrote the editor's status line (a row above the viewport) at a wall-clock moment.
# The viewport follows the editor's layout (imgui.ini, read from the folder this runs in), so delete imgui.ini before each run: the checkpoints are a same-machine value
# and the expectation is that the two recordings are EQUAL, not a number.
# Under Xvfb where there is no display (the cloud's), directly where there is one (`--hidden` shows no window).
ENGINE=$1; SCENE=$2; OUT=$3; TOUCH=$4; FRAMES=${5:-240}
# The copy lives at ONE path for both runs (beside the output prefix): the recording names the scene it was made on in its second line, so two copies in two
# temporary folders would make the recordings differ in that line alone.
COPYDIR="$(dirname "$OUT")/etouch-scene"
rm -rf "$COPYDIR"; mkdir -p "$COPYDIR"
COPY=$COPYDIR/$(basename "$SCENE")
cp "$SCENE" "$COPY"
RUN=("$ENGINE" --hidden --frames "$FRAMES" --fixed-step --window 1280x720 --scene "$COPY" --record "$OUT.replay")
if [ -z "$DISPLAY" ] && command -v xvfb-run >/dev/null; then RUN=(xvfb-run -a -s "-screen 0 1600x900x24" "${RUN[@]}"); fi
if [ "$TOUCH" = 1 ]; then
  ( while true; do touch "$COPY"; sleep 0.4; done ) &
  TP=$!
fi
timeout 600 "${RUN[@]}" > "$OUT.stdout" 2> "$OUT.stderr"
RC=$?
if [ -n "$TP" ]; then kill $TP 2>/dev/null; wait $TP 2>/dev/null; fi
echo "exit $RC"
grep -E "^checkpoint" "$OUT.replay" | head -20
grep -E " view " "$OUT.replay" | sort | uniq -c | sort -rn | head -5
rm -rf "$COPYDIR"

#!/usr/bin/env bash
#
# Proves a replay that a per-frame PAUSE has stopped FAILS, instead of ending as "Replay reproduced X of N"
# with exit status 0.
#
# The game's time dial refuses a pause asked for inside a tick (no tick runs while paused, so nothing in a
# tick could resume it) and a hidden replay has no live device to resume one with. What is left is per-frame
# code - a layer's OnUpdate - pausing from simulation state ("the player died") with no way back: the loop
# stops advancing, and before 28 November 2026 the run ended with a verdict that read like a pass while most of
# the recording had never been run. SupersonicApp now counts the frames a replay has been stopped for and, with
# --frames (nobody watching) and recorded ticks left, fails the run with its own message after
# TickPacer::kReplayStallFrames (600) of them.
#
# SupersonicApp needs a window and a device, so no suite can run it, and no game ships a layer that pauses and
# never resumes: tests/replay_stall_host.cpp is the smallest program that does. FOUR STEPS, and the last three are
# a set - the second and third prove the fourth can tell:
#
#   1. Record a short run of a scene with the engine.
#   2. THE CONTROL: replay it through the host with nothing pausing. It must succeed and say it reproduced
#      every tick, which is the host and the replay doing their ordinary job.
#   3. THE OTHER CONTROL: replay it with the game paused from OnUpdate at the LAST recorded tick, for more
#      frames than the stall threshold. It must succeed and say it reproduced every tick: a recording that has
#      run out is idle, not stalled (nothing is left to run), and a guard that failed this would fail every
#      replay whose game ends paused. This is the one that holds the guard's "with recorded ticks left".
#   4. Replay it through the host with a pause from OnUpdate at tick 40. It must FAIL, say the replay stalled at
#      tick 40, and stop at the threshold rather than run out the whole frame budget.
#
# The guard's other two conditions - nobody watching (--frames given) and the threshold itself - are held by
# test_timecontrol on TickPacer::ReplayIsStalled, the one function SupersonicApp asks; what NO check holds is the
# expression the app passes for "nobody watching" (`m_options.maxFrames > 0`), because a watched replay would have to
# run 600 stalled frames and be seen not to fail, minutes of lavapipe for one comparison. main() and the host
# share LaunchOptions::ReplayFailure for the verdict, which test_launchoptions holds and which tools/verify-replay.sh
# runs through main() for the diverged half of it.
#
#   tools/verify-replay-stall.sh --exe build-check/release/SupersonicEngine --host build-check/release/tests/replay_stall_host
#
# Needs a Vulkan device and somewhere to open a window, like tools/verify-replay.sh (xvfb-run is used when there is
# no display). About four minutes on lavapipe: the stalled run is 600 frames, the end-of-recording control 800.
# Exit status is the verdict.

set -euo pipefail

EXE=""
HOST=""
SCENE="assets/scenes/MainScene.scene"
STALL_AT=40

usage() { sed -n '3,46p' "$0" | sed 's/^# \{0,1\}//'; }

while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe)   EXE="${2:?--exe needs a path}"; shift 2 ;;
        --host)  HOST="${2:?--host needs a path}"; shift 2 ;;
        --scene) SCENE="${2:?--scene needs a path}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

cd "$(dirname "${BASH_SOURCE[0]}")/.."
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "--exe must name the engine binary" >&2; exit 2; }
[ -n "$HOST" ] && [ -f "$HOST" ] || { echo "--host must name replay_stall_host (built with the suites)" >&2; exit 2; }

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    command -v xvfb-run >/dev/null 2>&1 || { echo "No DISPLAY and no xvfb-run: the engine has nowhere to open a window." >&2; exit 1; }
    RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/supersonic-verify-replay-stall.XXXXXX")"
# shellcheck disable=SC2064
trap "rm -rf '$WORK'" EXIT
RECORDED="$WORK/session.replay"
OUT="$WORK/run.log"
CODE=0
run() {
    set +e
    ${RUNNER[@]+"${RUNNER[@]}"} "$@" > "$OUT" 2>&1
    CODE=$?
    set -e
}

echo "1/4  Recording 120 frames of $SCENE ..."
run "$EXE" --hidden --frames 120 --fixed-step --scene "$SCENE" --record "$RECORDED"
if [ "$CODE" -ne 0 ] || [ ! -f "$RECORDED" ]; then
    cat "$OUT"; echo "Recording failed (exit $CODE)." >&2; exit 1
fi
TICKS="$(grep -oE '^ticks [0-9]+$' "$RECORDED" | head -n 1 | cut -d' ' -f2)"
echo "     ${TICKS:-?} tick(s)"
[ -n "$TICKS" ] || { echo "The recording names no tick count." >&2; exit 1; }

echo "2/4  The control: the same replay with nothing pausing ..."
run env -u SUPERSONIC_STALL_AT_TICK "$HOST" --hidden --frames 150 --fixed-step --scene "$SCENE" --replay "$RECORDED"
if [ "$CODE" -ne 0 ]; then
    cat "$OUT"; echo "The control failed, and it should have passed." >&2; exit 1
fi
VERDICT="$(grep -m 1 'Replay reproduced' "$OUT" || true)"
if [ -z "$VERDICT" ] || grep -q 'Replay stalled' "$OUT"; then
    cat "$OUT"; echo "The control did not say it reproduced the recording." >&2; exit 1
fi
echo "     $VERDICT"

# The pause comes after the recording's last tick, and the run goes on for well past the threshold: 120 frames to
# get there plus 600 stalled ones, and some to spare.
echo "3/4  The other control: paused from OnUpdate at the LAST recorded tick ($TICKS), 800 frames, which must PASS ..."
run env SUPERSONIC_STALL_AT_TICK="$TICKS" "$HOST" --hidden --frames 800 --fixed-step --scene "$SCENE" --replay "$RECORDED"
if [ "$CODE" -ne 0 ]; then
    cat "$OUT"
    echo "A replay that had run every recorded tick and was then paused FAILED. An idle loop after the recording ends is not a stall." >&2
    exit 1
fi
VERDICT="$(grep -m 1 'Replay reproduced' "$OUT" || true)"
if [ -z "$VERDICT" ] || grep -q 'Replay stalled' "$OUT"; then
    cat "$OUT"; echo "It did not say it reproduced the recording, or called the idle loop a stall." >&2; exit 1
fi
echo "     $VERDICT"

echo "4/4  The same replay with the game paused from OnUpdate at tick $STALL_AT, which must FAIL ..."
run env SUPERSONIC_STALL_AT_TICK="$STALL_AT" "$HOST" --hidden --frames 900 --fixed-step --scene "$SCENE" --replay "$RECORDED"
if [ "$CODE" -eq 0 ]; then
    cat "$OUT"
    echo "A replay that a pause had stopped at tick $STALL_AT exited 0. That is the failure this script exists to catch." >&2
    exit 1
fi
if ! grep -qE "Replay stalled at tick ${STALL_AT} of ${TICKS}" "$OUT"; then
    cat "$OUT"
    echo "It failed, but not with the stall message naming tick $STALL_AT (exit $CODE)." >&2
    exit 1
fi
if grep -q 'Replay reproduced' "$OUT"; then
    cat "$OUT"; echo "It failed AND said it reproduced the recording." >&2; exit 1
fi
if grep -q 'Rendered 900 frame' "$OUT"; then
    cat "$OUT"; echo "It failed, but only after the whole frame budget: the run was not stopped at the threshold." >&2; exit 1
fi
if ! grep -q 'stopped advancing' "$OUT"; then
    cat "$OUT"; echo "It failed, but the host did not print the shared verdict (LaunchOptions::ReplayFailure)." >&2; exit 1
fi
echo "     $(grep -m 1 'Replay stalled' "$OUT")"

echo
echo "A replay stopped by a pause fails with its own message, and an idle one after the recording ends does not."

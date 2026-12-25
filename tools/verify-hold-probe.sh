#!/usr/bin/env bash
#
# Proves what the REAL APP hands a layer under a WORLD HOLD: no event, and no contact edge it already delivered.
#
# A world hold (core/TimeControl.hpp) skips the engine's physics, flipbooks, scripts and contact tracker while layers keep
# ticking, and a layer reads the event queue and the contact tracker on every tick. Two lines of SimulationDriver::Simulate
# (src/core/SimulationDriver.cpp: the tick, moved out of SupersonicApp::Run by HU17 C3) carry that - EventQueue::BeginTick(registry,
# held), and ContactTracker::HoldTick on a held tick. Until the driver existed no suite could construct the app, so a mistake in
# either passed every suite: before the S7 fix pass a held tick delivered the event queue's contents to the layers and cleared them
# with no script having run (a listener script never heard an event emitted in the tick that asked for the hold), and a layer
# re-read the last real tick's contact Enter on every held tick. test_simdriver now holds both through the driver (the sinks case
# and testAHeldTickTellsTheTrackerNothingStartedAndNothingStopped); this probe is the same two lines through the REAL app.
#
# tests/replay_stall_host.cpp, with SUPERSONIC_HOLD_PROBE_AT=T, runs the real SupersonicApp with a layer that emits one event
# and asks for a 5-tick hold at tick T and reads what it is delivered on the ticks after. It prints `[Probe] PASS` and exits 0, or
# prints `[Probe] FAIL: ...` and exits 1; this script runs it and requires BOTH the exit status and the PASS line (a run that
# never reached the tick would exit 0 and say nothing). T=46 is a tick of assets/scenes/MainScene.scene at which the tracker has just
# produced an Enter, and since S1 the tracker stands above the layers, so the layer that asks for the hold reads that Enter in the
# very tick it asks (it used to read it in the first held tick, after the tracker had been told nothing yet): the probe says NOTHING
# TO CHECK, and fails, if the asking tick read no edge, because a tracker that repeated one on a held tick would then pass. If MainScene or the physics changes and the probe says so, list the ticks that have edges with
# SUPERSONIC_HOLD_PROBE_AT=0 and move AT.
#
#   tools/verify-hold-probe.sh --host build-check/release/tests/replay_stall_host
#
# Needs a Vulkan device and somewhere to open a window, like tools/verify-replay.sh (xvfb-run is used when there is no
# display). Seconds on lavapipe. Exit status is the verdict.

set -euo pipefail

HOST=""
SCENE="assets/scenes/MainScene.scene"
AT=46

usage() { sed -n '3,26p' "$0" | sed 's/^# \{0,1\}//'; }

while [ "$#" -gt 0 ]; do
    case "$1" in
        --host)  HOST="${2:?--host needs a path}"; shift 2 ;;
        --scene) SCENE="${2:?--scene needs a path}"; shift 2 ;;
        --at)    AT="${2:?--at needs a tick}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

cd "$(dirname "${BASH_SOURCE[0]}")/.."
[ -n "$HOST" ] && [ -f "$HOST" ] || { echo "--host must name replay_stall_host (built with the suites)" >&2; exit 2; }

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    command -v xvfb-run >/dev/null 2>&1 || { echo "No DISPLAY and no xvfb-run: the host has nowhere to open a window." >&2; exit 1; }
    RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
fi

OUT="$(mktemp "${TMPDIR:-/tmp}/supersonic-verify-hold-probe.XXXXXX")"
# shellcheck disable=SC2064
trap "rm -f '$OUT'" EXIT

echo "The hold probe at tick $AT of $SCENE (120 frames, fixed step) ..."
set +e
env SUPERSONIC_HOLD_PROBE_AT="$AT" ${RUNNER[@]+"${RUNNER[@]}"} "$HOST" --hidden --frames 120 --fixed-step --scene "$SCENE" > "$OUT" 2>&1
CODE=$?
set -e
grep '^\[Probe\]' "$OUT" || true

if [ "$CODE" -ne 0 ] || grep -q '^\[Probe\] FAIL' "$OUT"; then
    echo "The hold probe failed (host exit $CODE); what the layer was delivered is above. NOTHING TO CHECK means the tick has no" >&2
    echo "contact edge to repeat (move --at); any other FAIL is the app delivering under a hold what it must not." >&2
    exit 1
fi
if ! grep -q '^\[Probe\] PASS' "$OUT"; then
    cat "$OUT"
    echo "The probe never said PASS: it did not reach the end of the hold, so nothing was checked." >&2
    exit 1
fi
echo
echo "Under a hold the app delivers no event and no repeated contact edge, and the event arrives once on the first tick after."

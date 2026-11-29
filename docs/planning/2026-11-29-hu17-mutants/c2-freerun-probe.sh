#!/usr/bin/env bash
# HU17 C2. A ONE-OFF, NOT A GATE: its numbers depend on the wall clock. Run the trace host (tests/sim_trace_host) FREE-RUNNING (no
# --fixed-step, the branch every player takes: the four launches of `tools/check.sh validation` that are not --fixed-step run it too
# and look at nothing it computes), stop it for half a second with SIGSTOP/SIGCONT once its trace has 100 frames, and read what the
# trace says the frame-delta clamp did: that frame's `dropped` column (clock.droppedSeconds) rises by about 0.47 s (the stall, less
# the 0.10 s the clamp let through, less the pacer's cap), five ticks run in it, and the run's total is about 0.6 s. The unmodified
# app and this build agree within the noise; a Run that hands the clamp's excess on as 0 (total 0.05), swaps the two readings or
# replaces the earlier one before the call (no tick at all), drops the replacement (about 2900 s dropped) or feeds the raw delta
# (0.9 s in that frame) does not. The perf sample and the limiter's work seconds are not visible here: the source-text case holds
# them.
# usage: c2-freerun-probe.sh HOST TAG OUTDIR [ROOT=the repository root]
#   HOST    the trace host binary, built beside the engine (build/tests/sim_trace_host); copied under a name of its own so that
#           only THIS run's process is stopped
#   TAG     a label for the run, and the sub-folder of OUTDIR it writes (`stdout`, `trace`)
#   OUTDIR  created if need be; relative to where you are, not to ROOT
#   ROOT    where the engine's assets are (the host opens assets/scenes/MainScene.scene there)
# Exit status: 0 the probe ran and printed its line, 1 the host failed or wrote no trace, 2 a bad argument, 77 NOT CHECKED (no
# display and no xvfb-run, no pkill or python3, or the trace never held 100 frames, so nothing was stopped: a skip, never a pass).
# Measured on Linux (GCC 13.3, lavapipe under Xvfb). Not tried on a Mac.
set -u

if [ $# -lt 3 ] || [ $# -gt 4 ]; then
    echo "usage: $0 HOST TAG OUTDIR [ROOT]" >&2
    exit 2
fi
host=$1; tag=$2; out=$3; root=${4:-$(cd "$(dirname "$0")/../../.." && pwd)}

if [ ! -f "$host" ] || [ ! -x "$host" ]; then
    echo "c2-freerun-probe.sh: HOST '$host' is not an executable file (build the target sim_trace_host)" >&2
    exit 2
fi
if [ ! -f "$root/assets/scenes/MainScene.scene" ]; then
    echo "c2-freerun-probe.sh: ROOT '$root' has no assets/scenes/MainScene.scene (the host runs from the repository root)" >&2
    exit 2
fi
for tool in pkill python3 mktemp; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "NOT CHECKED - no $tool on PATH (the probe stops the host with pkill, reads its trace with python3 and works in a mktemp folder)" >&2
        exit 77
    fi
done
runner=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        runner=(xvfb-run -a)
    else
        echo "NOT CHECKED - there is nowhere to open a window (no DISPLAY and no xvfb-run). Install xvfb (and mesa-vulkan-drivers for a software Vulkan device)." >&2
        exit 77
    fi
fi

# OUTDIR is made absolute before the cd to ROOT below: the host's redirect and the final copy run after it.
mkdir -p "$out/$tag" || { echo "c2-freerun-probe.sh: cannot create $out/$tag" >&2; exit 2; }
out=$(cd "$out" && pwd) || exit 2

dir=$(mktemp -d /tmp/hu17-freerun.XXXXXX) || exit 2
name="frprobe$$"
wrapper=""
# Whatever ends the script (an interrupt between SIGSTOP and SIGCONT included) must not leave the host stopped or running.
cleanup() {
    pkill -CONT -x "$name" 2>/dev/null    # a stopped process holds a TERM until it is continued
    pkill -TERM -x "$name" 2>/dev/null    # on a normal end there is none left to match
    if [ -n "$wrapper" ]; then
        # xvfb-run removes its X server when the program it runs ends: give it the moment that takes, and no more than five seconds.
        for _ in $(seq 1 25); do kill -0 "$wrapper" 2>/dev/null || break; sleep 0.2; done
        kill -0 "$wrapper" 2>/dev/null && kill -KILL "$wrapper" 2>/dev/null
    fi
    rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

cp "$host" "$dir/$name" || exit 2
printf '{"Game": true, "Title": "freerun"}\n' > "$dir/game.manifest"
cd "$root" || exit 2
SUPERSONIC_TRACE="$dir/trace" ${runner[@]+"${runner[@]}"} "$dir/$name" --hidden --window 320x180 --frames 400 --scene assets/scenes/MainScene.scene > "$out/$tag/stdout" 2>&1 &
wrapper=$!
stopped=no
for i in $(seq 1 3000); do
    if [ -f "$dir/trace" ] && [ "$(grep -c '^F ' "$dir/trace")" -ge 100 ]; then
        pkill -STOP -x "$name" && stopped=yes
        sleep 0.5
        pkill -CONT -x "$name"
        break
    fi
    kill -0 "$wrapper" 2>/dev/null || break   # the host is gone (it failed to start): do not wait out the rest of the loop
    sleep 0.01
done
wait "$wrapper"; rc=$?
wrapper=""
if [ "$stopped" = no ]; then
    echo "NOT CHECKED - nothing was stopped: the trace never held 100 frames within the wait, or pkill found no process named $name (the host's own output is in $out/$tag/stdout; it exited $rc)" >&2
    exit 77
fi
if [ ! -f "$dir/trace" ]; then
    echo "$tag: FAILED - the host wrote no trace (exit $rc; its output is in $out/$tag/stdout)" >&2
    exit 1
fi
cp "$dir/trace" "$out/$tag/trace" || exit 1
python3 - "$out/$tag/trace" "$tag" "$stopped" "$rc" <<'PY' || exit 1
import struct, sys
path, tag, stopped, rc = sys.argv[1:5]
rows = [l.split() for l in open(path) if l.startswith('F ')]
def dbl(h): return struct.unpack('>d', bytes.fromhex(h))[0]
frames = [(int(r[1]), int(r[2]), dbl(r[5])) for r in rows]   # frame, tick, dropped
jumps = [(frames[i][0], frames[i][2] - frames[i-1][2], frames[i][1] - frames[i-1][1]) for i in range(1, len(frames))]
big = max(jumps, key=lambda j: j[1]) if jumps else None
print(f"{tag}: exit {rc}, stopped {stopped}, {len(frames)} F lines, last tick {frames[-1][1] if frames else None}, total dropped {frames[-1][2]:.6f} s, "
      f"largest one-frame increase of droppedSeconds {big[1]:.6f} s at frame {big[0]} ({big[2]} ticks that frame)" if big else f"{tag}: nothing")
PY
[ "$rc" -eq 0 ] || exit 1
exit 0

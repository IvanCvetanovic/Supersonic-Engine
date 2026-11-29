#!/usr/bin/env bash
# HU17 C2. A ONE-OFF, NOT A GATE: its numbers depend on the wall clock. Run the trace host (tests/sim_trace_host) FREE-RUNNING (no
# --fixed-step, the branch every player takes and no gate runs), stop it for half a second with SIGSTOP/SIGCONT once its trace has
# 100 frames, and read what the trace says the frame-delta clamp did: that frame's `dropped` column (clock.droppedSeconds) rises by
# about 0.47 s (the stall, less the 0.10 s the clamp let through, less the pacer's cap), five ticks run in it, and the run's
# total is about 0.6 s. The unmodified app and this build agree within the noise; a Run that hands the clamp's excess on as 0
# (total 0.05), swaps the two readings or replaces the earlier one before the call (no tick at all), drops the replacement (about
# 2900 s dropped) or feeds the raw delta (0.9 s in that frame) does not. The perf sample and the limiter's work seconds are not
# visible here: the source-text case holds them.
# usage: freerun_probe.sh HOST TAG OUTDIR [ROOT=the repository root]   (needs xvfb-run when there is no display)
# The host is copied under a name of its own so that only THIS run's process is stopped.
host=$1; tag=$2; out=$3; root=${4:-$(cd "$(dirname "$0")/../../.." && pwd)}
mkdir -p "$out/$tag"; dir=$(mktemp -d /tmp/hu17-freerun.XXXXXX)
name="frprobe$$"; cp "$host" "$dir/$name"
printf '{"Game": true, "Title": "freerun"}\n' > "$dir/game.manifest"
cd "$root" || exit 2
SUPERSONIC_TRACE="$dir/trace" xvfb-run -a "$dir/$name" --hidden --window 320x180 --frames 400 --scene assets/scenes/MainScene.scene > "$out/$tag/stdout" 2>&1 &
wrapper=$!
stopped=no
for i in $(seq 1 3000); do
    if [ -f "$dir/trace" ] && [ "$(grep -c '^F ' "$dir/trace")" -ge 100 ]; then
        pkill -STOP -x "$name" && stopped=yes
        sleep 0.5
        pkill -CONT -x "$name"
        break
    fi
    sleep 0.01
done
wait $wrapper; rc=$?
cp "$dir/trace" "$out/$tag/trace"
python3 - "$out/$tag/trace" "$tag" "$stopped" "$rc" <<'PY'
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
rm -rf "$dir"

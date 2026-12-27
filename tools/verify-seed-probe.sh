#!/usr/bin/env bash
#
# Proves what the REAL APP does with the RUN SEED: a recording carries the seed a game claimed, and a replay pins it before any
# layer attaches, so a game that took its seed from entropy gets the recorded one back and the run reproduces.
#
# Two lines of RecordingSession carry that - the recorder's InputRecording::CaptureRunSeed on the first tick (Step), and the
# replayer's InputRecording::PinRunSeed (SetUp) - and test_replay runs them since HU17 (C1) moved the session out of the app. What
# no suite can construct is the app that CALLS them: SetUp at the end of its constructor, before any layer attaches, and Step at the
# top of every tick. tests/replay_stall_host.cpp, with
# SUPERSONIC_SEED_PROBE=1, runs the real SupersonicApp with a layer that does what a game wanting a different run each time does:
# it claims a seed from entropy (the steady clock) in OnAttach, uses the number it is GIVEN BACK to place an entity, and draws one
# number a tick from a shared stream. This script:
#
#   1. records a run: the file must say version 3 and carry a `seed` line, and the layer must have been given its own claim;
#   2. replays it: the layer asks for OTHER entropy and must be given the recorded seed back, and every checkpoint reproduces
#      (checkpoint 0 included: the entity's position is hashed state that depends on the seed in force, so a pin that arrived after
#      OnAttach would diverge there);
#   3. CONTROL, the same file with its `seed` line removed: the layer's own entropy is in force, so the replay must FAIL;
#   4. CONTROL, the same file with another seed in it: the replay must FAIL, and at the first checkpoint (tick 0), because the
#      layer places its entity by the seed in force.
#
# A control that passes is reported as broken: a check that cannot fail proves nothing, and this repository has shipped that shape of
# mistake before.
#
#   tools/verify-seed-probe.sh --host build-check/release/tests/replay_stall_host
#
# Needs a Vulkan device and somewhere to open a window, like tools/verify-replay.sh (xvfb-run is used when there is no display).
# Seconds on lavapipe. Exit status is the verdict.

set -euo pipefail

HOST=""
SCENE="assets/scenes/MainScene.scene"
FRAMES=130

usage() { sed -n '3,28p' "$0" | sed 's/^# \{0,1\}//'; }

while [ "$#" -gt 0 ]; do
    case "$1" in
        --host)   HOST="${2:?--host needs a path}"; shift 2 ;;
        --scene)  SCENE="${2:?--scene needs a path}"; shift 2 ;;
        --frames) FRAMES="${2:?--frames needs a count}"; shift 2 ;;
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

DIR="$(mktemp -d "${TMPDIR:-/tmp}/supersonic-verify-seed-probe.XXXXXX")"
# shellcheck disable=SC2064
trap "rm -rf '$DIR'" EXIT

host() { env SUPERSONIC_SEED_PROBE=1 ${RUNNER[@]+"${RUNNER[@]}"} "$HOST" --hidden --frames "$FRAMES" --fixed-step --scene "$SCENE" "$@"; }

echo "1/4  Recording $FRAMES frames of $SCENE with a game that claims a seed from entropy ..."
set +e
host --record "$DIR/run.replay" > "$DIR/record.log" 2>&1
CODE=$?
set -e
grep '^\[SeedProbe\]' "$DIR/record.log" || true
[ "$CODE" -eq 0 ] || { cat "$DIR/record.log"; echo "The recording run failed (exit $CODE)." >&2; exit 1; }
head -1 "$DIR/run.replay" | grep -qx 'SUPERSONICREPLAY 3' || { echo "A claimed seed must make the file version 3; its first line is: $(head -1 "$DIR/run.replay")" >&2; exit 1; }
SEEDLINE="$(grep '^seed ' "$DIR/run.replay" || true)"
[ -n "$SEEDLINE" ] || { echo "The recording has no seed line although the game claimed one." >&2; exit 1; }
RECORDED_HEX="${SEEDLINE#seed }"
# A Windows build writes CR LF to a redirected stream, and the two patterns below end at the end of a line.
CLAIMED="$(sed -n 's/^\[SeedProbe\] claimed \([0-9]*\), in force \([0-9]*\)$/\1 \2/p' <(tr -d '\r' < "$DIR/record.log") | head -1)"
[ -n "$CLAIMED" ] || { echo "The layer did not report its claim." >&2; exit 1; }
ENTROPY="${CLAIMED% *}"; INFORCE="${CLAIMED#* }"
[ "$ENTROPY" = "$INFORCE" ] || { echo "While recording, the layer's own claim must be in force (claimed $ENTROPY, in force $INFORCE)." >&2; exit 1; }
printf '     recorded: %s, the layer was given its own claim back (%s)\n' "$SEEDLINE" "$INFORCE"
# The seed in the file, as the number the layer saw.
[ "$(printf '%d' "0x$RECORDED_HEX")" = "$(printf '%d' "$ENTROPY")" ] || { echo "The file's seed ($RECORDED_HEX) is not the one the layer was given ($ENTROPY)." >&2; exit 1; }

echo "2/4  Replaying it: the layer asks for other entropy and must be given the recorded seed back ..."
set +e
host --replay "$DIR/run.replay" > "$DIR/replay.log" 2>&1
CODE=$?
set -e
grep -E '^\[SeedProbe\]|Replay reproduced|diverged' "$DIR/replay.log" || true
REPLAYED="$(sed -n 's/^\[SeedProbe\] claimed \([0-9]*\), in force \([0-9]*\)$/\1 \2/p' <(tr -d '\r' < "$DIR/replay.log") | head -1)"
[ -n "$REPLAYED" ] || { cat "$DIR/replay.log"; echo "The replay run did not report the layer's claim." >&2; exit 1; }
[ "${REPLAYED% *}" != "$ENTROPY" ] || { echo "The replay's entropy was the recording's by chance; run it again." >&2; exit 1; }
[ "${REPLAYED#* }" = "$ENTROPY" ] || { echo "The replay's layer was given ${REPLAYED#* }, not the recorded seed $ENTROPY." >&2; exit 1; }
[ "$CODE" -eq 0 ] || { echo "The replay did not reproduce the recording (exit $CODE)." >&2; exit 1; }
grep -q 'Replay reproduced' "$DIR/replay.log" || { echo "The replay never said it reproduced the recording." >&2; exit 1; }

control() {
    local name="$1" file="$2" want="$3"
    set +e
    host --replay "$file" > "$DIR/control.log" 2>&1
    local code=$?
    set -e
    grep -E 'diverged' "$DIR/control.log" | head -1 || true
    if [ "$code" -eq 0 ]; then
        echo "CONTROL BROKEN: $name reproduced. A replay that cannot tell the seed from another proves nothing." >&2
        exit 1
    fi
    grep -q "diverged at tick $want" "$DIR/control.log" || { cat "$DIR/control.log"; echo "CONTROL INCONCLUSIVE: $name failed, but not by diverging at tick $want." >&2; exit 1; }
}

echo "3/4  Control: the same file with its seed line removed must FAIL ..."
grep -v '^seed ' "$DIR/run.replay" > "$DIR/noseed.replay"
control "a recording with no seed" "$DIR/noseed.replay" 0

echo "4/4  Control: the same file with another seed in it must FAIL ..."
sed 's/^seed .*/seed 00000000000000a5/' "$DIR/run.replay" > "$DIR/other.replay"
control "a recording with another seed" "$DIR/other.replay" 0

echo
echo "The recorder keeps the seed a game claimed, the replayer pins it before the layer attaches, and a replay without it, or with another, fails at tick 0."

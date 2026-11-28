#!/usr/bin/env bash
#
# Proves the determinism claim, locally, in under a minute - on Linux and macOS.
# tools/verify-replay.ps1 is the same check for Windows; the two are kept in
# step by hand, and the comments there say why each step exists. In brief:
#
# THREE STEPS, AND THE THIRD IS THE ONE THAT MATTERS.
#
#   1. Record a session.
#   2. Replay it. It must reproduce.
#   3. Corrupt one checkpoint and replay again. It must FAIL, at the tick that
#      was corrupted.
#
# Without step 3 this is a test that passes without checking anything. A replay
# harness that never diverges and a replay harness that cannot detect divergence
# produce identical output on step 2, and this project has shipped that shape of
# mistake before - see docs/planning/2026-08-28-determinism-audit.md, where the
# state hash agreed with everything because it was reading the wrong field.
#
# WHAT STEP 2 DOES NOT PROVE, AND --expect-checkpoints DOES. A replay that reproduces its own recording says the
# run is self-consistent, and a build whose wiring was wrong - physics running while the world is held, say -
# records and replays itself cleanly too. --expect-checkpoints "TICK:HASH,TICK:HASH,..." compares what step 1
# recorded with values pinned from an earlier, trusted build, so a run that moved fails here with both lists
# printed. It is for a scene whose checkpoints are meant to be a constant (tools/check.sh replay passes
# MainScene's and TimeStutter's); a legitimately moved value is re-pinned in the same commit as the UPGRADING
# entry that explains it, with the old and the new, and never to get green.
#
# WHAT THIS DOES NOT PROVE. The demo scene reads no input inside a tick, so a
# green run here shows the simulation reproduces and NOT that recorded input
# drives it. That claim is carried by test_replay's last four cases, which run
# under ctest. Do not read this script as covering them.
#
# It needs a Vulkan device and somewhere to open a window. A GPU and a desktop
# are the ordinary case. A machine with neither is enough as well: Mesa's
# lavapipe is a Vulkan device in software (mesa-vulkan-drivers), and when there
# is no DISPLAY and xvfb-run is installed the engine is started under it - which
# is how a Linux box with no screen, this project's CI runner included, runs it.
#
#   tools/verify-replay.sh
#   tools/verify-replay.sh --config Release --scene assets/scenes/MainScene.scene
#   tools/verify-replay.sh --exe build-check/release/SupersonicEngine --frames 300
#   tools/verify-replay.sh --scene assets/scenes/TimeStutter.scene \
#       --expect-checkpoints 0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f
#
# Exit status is the verdict: 0 when the replay reproduces AND the corrupted
# one is caught at the right tick, non-zero otherwise, with the engine's output
# printed so the failure can be read.

set -euo pipefail

CONFIG="Debug"
SCENE="assets/scenes/MainScene.scene"
FRAMES=180
EXE=""
EXPECT=""

usage() {
    cat <<'USAGE'
usage: tools/verify-replay.sh [--config <Debug|Release>] [--scene <path>]
                              [--frames <n>] [--exe <engine binary>]
                              [--expect-checkpoints <tick:hash,tick:hash,...>]
USAGE
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --config) CONFIG="${2:?--config needs a value}"; shift 2 ;;
        --scene)  SCENE="${2:?--scene needs a path}"; shift 2 ;;
        --frames) FRAMES="${2:?--frames needs a count}"; shift 2 ;;
        --exe)    EXE="${2:?--exe needs a path}"; shift 2 ;;
        --expect-checkpoints) EXPECT="${2:?--expect-checkpoints needs tick:hash,tick:hash,...}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

# From the project root: asset paths resolve against the working directory, so
# running this from tools/ would fail to find shaders and look like a bug in the
# engine rather than in the invocation.
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# Multi-config generators put the binary under build/<Config>/; single-config
# ones (Ninja, Makefiles) put it straight in build/. --exe overrides both, for
# a build tree somewhere else - tools/check.sh's, or a game's.
if [ -z "$EXE" ]; then
    for candidate in "build/$CONFIG/SupersonicEngine" "build/SupersonicEngine" \
                     "build/$CONFIG/SupersonicEngine.exe" "build/SupersonicEngine.exe"; do
        if [ -f "$candidate" ]; then EXE="$candidate"; break; fi
    done
fi
if [ -z "$EXE" ] || [ ! -f "$EXE" ]; then
    echo "No engine binary. Build first: cmake --build build --config $CONFIG" >&2
    exit 1
fi

# A window needs a display. On Linux with none, xvfb-run supplies one; the
# engine opens its window hidden anyway, so the virtual screen is never drawn
# to by anything else.
RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        RUNNER=(xvfb-run -a)
        echo "No DISPLAY: running the engine under xvfb-run."
    else
        echo "No DISPLAY and no xvfb-run: the engine has nowhere to open a window." >&2
        echo "Install xvfb (and mesa-vulkan-drivers for a software Vulkan device)." >&2
        exit 1
    fi
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/supersonic-verify-replay.XXXXXX")"
# shellcheck disable=SC2064  # expand now: the value is fixed for the run
trap "rm -rf '$WORK'" EXIT
RECORDED="$WORK/session.replay"
CORRUPT="$WORK/corrupted.replay"
OUT="$WORK/engine.log"

# Output captured rather than streamed: the verdict line is what this script
# decides on, and the profiler report around it is noise here. THE EXIT CODE IS
# THE VERDICT, read explicitly, so a loader warning on stderr about somebody
# else's layer is not mistaken for a failure of the engine's.
CODE=0
invoke_engine() {
    set +e
    # ${RUNNER[@]+...}: an EMPTY array under `set -u` is an unbound variable in
    # bash before 4.4, which includes the 3.2 macOS ships as /bin/bash.
    ${RUNNER[@]+"${RUNNER[@]}"} "$EXE" --hidden "$@" > "$OUT" 2>&1
    CODE=$?
    set -e
}

echo "1/3  Recording $FRAMES frames of $SCENE ..."
invoke_engine --frames "$FRAMES" --fixed-step --scene "$SCENE" --record "$RECORDED"
if [ "$CODE" -ne 0 ] || [ ! -f "$RECORDED" ]; then
    cat "$OUT"
    echo "Recording failed (exit $CODE)." >&2
    exit 1
fi
# A scene that names a script nobody registered did not run it. The usual cause is the plugin: the
# sample scripts live in GameScripts, which the engine loads from beside its own binary, and an --exe
# outside the build tree has none there. Nothing else notices - an entity that nothing drives is as
# deterministic as any, so the replay below reproduces and the corrupted checkpoint is caught, over a
# world without the behaviour the scene exists to show (SignalDemo's emitter and listeners; no
# event, no group). Every verdict after this one would read green about a different run, so this is
# NOT CHECKED, and fails, as tools/check.sh validation does for a run that could not make its claim.
if grep -q "No script named '" "$OUT"; then
    grep "No script named '" "$OUT" | sort -u | head -n 5
    echo "NOT CHECKED: $SCENE names a script that is not registered, so that behaviour was not run." >&2
    echo "Build the plugin beside the engine (cmake --build <tree> --target GameScripts) and use --exe on" >&2
    echo "a binary that has GameScripts next to it." >&2
    exit 1
fi
TICKS="$(grep -oE '^ticks [0-9]+$' "$RECORDED" | head -n 1 | cut -d' ' -f2)"
POINTS="$(grep -cE '^checkpoint ' "$RECORDED" || true)"
BYTES="$(wc -c < "$RECORDED" | tr -d ' ')"
echo "     ${TICKS:-?} tick(s), ${POINTS} checkpoint(s), ${BYTES} bytes"

# The recorded checkpoints against the pinned ones, before anything is replayed: all of them, in order, so a
# checkpoint that went missing or appeared fails as well as one that moved.
if [ -n "$EXPECT" ]; then
    ACTUAL="$(grep -E '^checkpoint [0-9]+ ' "$RECORDED" | awk '{ printf "%s%s:%s", (NR > 1 ? "," : ""), $2, $3 }')"
    if [ "$ACTUAL" != "$EXPECT" ]; then
        echo "The recorded checkpoints are not the pinned ones." >&2
        echo "  pinned: $EXPECT" >&2
        echo "  actual: $ACTUAL" >&2
        echo "A run that stops reproducing a trusted build is a bug, never a value to re-pin. If the change is meant to" >&2
        echo "move the simulation, the entry in UPGRADING.md gives the old and the new value, and the pin moves with it." >&2
        exit 1
    fi
    echo "     checkpoints are the pinned ones: $EXPECT"
fi

echo "2/3  Replaying it ..."
invoke_engine --frames "$FRAMES" --fixed-step --scene "$SCENE" --replay "$RECORDED"
if [ "$CODE" -ne 0 ]; then
    cat "$OUT"
    echo "The replay did not reproduce, and it should have." >&2
    exit 1
fi
VERDICT="$(grep -m 1 'Replay reproduced' "$OUT" || true)"
if [ -z "$VERDICT" ]; then
    cat "$OUT"
    echo "The replay exited 0 but never said it reproduced." >&2
    exit 1
fi
echo "     $VERDICT"

# --- the negative control -------------------------------------------------
#
# One checkpoint, one line. The LAST checkpoint rather than the first, so the
# run has to get all the way there before disagreeing - corrupting tick zero
# would also pass a harness that only ever checks its first checkpoint.
echo "3/3  Corrupting one checkpoint, which must be caught ..."
if [ "${POINTS:-0}" -lt 2 ]; then
    echo "The recording has fewer than two checkpoints; there is nothing to corrupt meaningfully." >&2
    exit 1
fi
AT="$(grep -nE '^checkpoint [0-9]+ ' "$RECORDED" | tail -n 1 | cut -d: -f1)"
TICK="$(sed -n "${AT}p" "$RECORDED" | cut -d' ' -f2)"
awk -v at="$AT" -v tick="$TICK" \
    'NR == at { print "checkpoint " tick " deadbeefdeadbeef"; next } { print }' \
    "$RECORDED" > "$CORRUPT"

invoke_engine --frames "$FRAMES" --fixed-step --scene "$SCENE" --replay "$CORRUPT"
if [ "$CODE" -eq 0 ]; then
    cat "$OUT"
    echo "A corrupted checkpoint replayed CLEANLY. The oracle is not checking anything." >&2
    exit 1
fi
REPORTED="$(grep -m 1 'diverged at tick' "$OUT" || true)"
if [ -z "$REPORTED" ]; then
    cat "$OUT"
    echo "It failed, but never said where. A divergence with no tick number is not a bug report." >&2
    exit 1
fi
if ! grep -qE "tick ${TICK}([^0-9]|$)" <<< "$REPORTED"; then
    cat "$OUT"
    echo "Reported the wrong tick. Corrupted $TICK, got: $REPORTED" >&2
    exit 1
fi
echo "     $REPORTED"

echo
echo "Replay reproduces, and a one-byte change is caught at the right tick."

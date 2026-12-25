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
# FOUR FLAGS ADDED FOR HU17 (the headless run and the extractable driver), all additive: absent, the script does what it did.
#
#   --packaged     Run as a PACKAGED GAME. The engine is copied, with the shared libraries beside it (the script plugin
#                  GameScripts is found from beside the executable), into a scratch folder with a game.manifest saying
#                  "Game": true, as tools/fixtures.py does, and the COPY is what every step runs, from the repository root.
#                  Every run must say "[GameRuntime] Running as a packaged game" or the script refuses it: a manifest
#                  that was not read would make this the editor-mode run again. WHY: the pins were recorded by the
#                  editor-mode app, where initECS builds the demo scene and the load then clears the registry and recycles
#                  its handles; a packaged game and a headless host start from a fresh registry (HU17 card, H6). The
#                  checkpoints of the two modes are expected to be equal, and this is how that is measured.
#   --step <s>     The frame step, as `--fixed-step <s>`. Absent: today's bare --fixed-step (1/60). A recording is valid
#                  at the step it was made at: the replay steps the same way, and a recording made at 0.04 is
#                  two to three ticks a frame.
#   --window <W>x<H>  The engine's own --window, for every run. Absent: the engine's default (1280x720, about fifteen seconds a
#                  MainScene run on lavapipe). The simulation's hash does not read the window (K1, K4, K6 and K7 of the corpus, run at
#                  320x180, record the pinned checkpoints), so a scene whose pin was recorded at any size is checked faster at a small one.
#   --env VAR=VALUE  A variable in the environment of the engine runs, repeatable. For the trace host
#                  (tests/sim_trace_host.cpp), whose layers are chosen by SUPERSONIC_TRACE_EXTRAS.
#   --exe may also name the trace host or any program that takes the engine's arguments and returns what main() does for
#                  a replay.
#
# ONE MORE, ALSO ADDITIVE (HU17, C6):
#
#   --headless     Run the engine with NO window, device or audio: `"$EXE" --headless "$@"`, with no display runner and no `--hidden`. $EXE is
#                  SupersonicHeadless (or SupersonicEngine, which routes the flag the same way but still needs the Vulkan loader to start). Everything
#                  else is as above: the three steps, --expect-checkpoints, both corrupted-checkpoint controls and the `No script named '` NOT
#                  CHECKED text (a headless run REFUSES a scene whose script is not registered, exit 2, where the windowed app only warns). Both replay
#                  legs already pass --frames, which a headless run accepts; the verdict lines it greps are the session's own, which a headless run
#                  prints unchanged before its one `[Headless]` result line.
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
PACKAGED=0
HEADLESS=0
STEP=""
WINDOW=""
ENVS=()

usage() {
    cat <<'USAGE'
usage: tools/verify-replay.sh [--config <Debug|Release>] [--scene <path>]
                              [--frames <n>] [--exe <engine binary>]
                              [--expect-checkpoints <tick:hash,tick:hash,...>]
                              [--packaged] [--headless] [--step <seconds>] [--window <W>x<H>] [--env VAR=VALUE]...
USAGE
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --config) CONFIG="${2:?--config needs a value}"; shift 2 ;;
        --scene)  SCENE="${2:?--scene needs a path}"; shift 2 ;;
        --frames) FRAMES="${2:?--frames needs a count}"; shift 2 ;;
        --exe)    EXE="${2:?--exe needs a path}"; shift 2 ;;
        --expect-checkpoints) EXPECT="${2:?--expect-checkpoints needs tick:hash,tick:hash,...}"; shift 2 ;;
        --packaged) PACKAGED=1; shift ;;
        --headless) HEADLESS=1; shift ;;
        --step)   STEP="${2:?--step needs seconds}"; shift 2 ;;
        --window) WINDOW="${2:?--window needs <W>x<H>}"; shift 2 ;;
        --env)    ENVS+=("${2:?--env needs VAR=VALUE}"); shift 2 ;;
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
if [ "$HEADLESS" -eq 0 ] && [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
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
CORRUPT_MID="$WORK/corrupted-mid.replay"
OUT="$WORK/engine.log"

# --packaged: the engine as a game. A copy of the binary and of every shared library beside it (the script plugin among
# them: the engine finds GameScripts from beside its own executable) goes into a folder of its own, a game.manifest saying
# "Game": true is written there, and the COPY is what runs, from the repository root, which is where it finds the assets.
# The manifest cannot live in the build tree: it would turn every launch of the editor from there into a game.
PACKAGED_LINE="[GameRuntime] Running as a packaged game"
if [ "$PACKAGED" -eq 1 ]; then
    PKG="$WORK/packaged"
    mkdir -p "$PKG"
    EXE_DIR="$(cd "$(dirname "$EXE")" && pwd)"
    cp "$EXE" "$PKG/"
    HAVE_PLUGIN=0
    # Every shared library beside the executable (the engine's own tree has the plugin there)...
    for lib in "$EXE_DIR"/*.so "$EXE_DIR"/*.dll "$EXE_DIR"/*.dylib; do
        [ -f "$lib" ] || continue
        cp "$lib" "$PKG/"
        case "$(basename "$lib")" in GameScripts.*) HAVE_PLUGIN=1 ;; esac
    done
    # ...and, for a host built into <tree>/tests/ (the trace host), the plugin from the tree's root, where it is written.
    if [ "$HAVE_PLUGIN" -eq 0 ]; then
        for lib in "$EXE_DIR"/../GameScripts.so "$EXE_DIR"/../GameScripts.dll "$EXE_DIR"/../GameScripts.dylib; do
            [ -f "$lib" ] || continue
            cp "$lib" "$PKG/"
            HAVE_PLUGIN=1
        done
    fi
    printf '{"Game": true, "Title": "Supersonic verify-replay", "ScriptPlugin": true}\n' > "$PKG/game.manifest"
    EXE="$PKG/$(basename "$EXE")"
    echo "Packaged game: $EXE (game.manifest written; plugin beside it: $([ "$HAVE_PLUGIN" -eq 1 ] && echo yes || echo no))."
fi

# The frame step: bare --fixed-step is 1/60; --step <s> is `--fixed-step <s>`; --window rides along with it. Absent, today's
# arguments exactly.
FIXED=(--fixed-step)
if [ -n "$STEP" ]; then FIXED=(--fixed-step "$STEP"); fi
if [ -n "$WINDOW" ]; then FIXED+=(--window "$WINDOW"); fi

# Output captured rather than streamed: the verdict line is what this script
# decides on, and the profiler report around it is noise here. THE EXIT CODE IS
# THE VERDICT, read explicitly, so a loader warning on stderr about somebody
# else's layer is not mistaken for a failure of the engine's.
CODE=0
invoke_engine() {
    set +e
    # ${RUNNER[@]+...}: an EMPTY array under `set -u` is an unbound variable in
    # bash before 4.4, which includes the 3.2 macOS ships as /bin/bash.
    if [ "$HEADLESS" -eq 1 ]; then
        # No runner and no --hidden: there is no window to open or to hide.
        ${ENVS[@]+env "${ENVS[@]}"} "$EXE" --headless "$@" > "$OUT" 2>&1
    else
        ${RUNNER[@]+"${RUNNER[@]}"} ${ENVS[@]+env "${ENVS[@]}"} "$EXE" --hidden "$@" > "$OUT" 2>&1
    fi
    CODE=$?
    set -e
    # A packaged run that did not start as a game read no manifest: its picture of the world is the editor's again.
    if [ "$PACKAGED" -eq 1 ] && ! grep -qF "$PACKAGED_LINE" "$OUT"; then
        cat "$OUT"
        echo "NOT CHECKED: --packaged, and the engine's log has no \"$PACKAGED_LINE\": the game.manifest beside the copy was not read." >&2
        exit 1
    fi
}

echo "1/3  Recording $FRAMES frames of $SCENE ..."
invoke_engine --frames "$FRAMES" "${FIXED[@]}" --scene "$SCENE" --record "$RECORDED"
# A headless run REFUSES a scene that names a script nobody registered (exit 2, `No script named '` in the line): that is the case the NOT CHECKED text below is for,
# and it must not read as "Recording failed" when the cause is a plugin that is not beside the program.
if [ "$HEADLESS" -eq 1 ] && [ "$CODE" -eq 2 ] && grep -q "No script named '" "$OUT"; then
    grep "No script named '" "$OUT" | sort -u | head -n 5
    echo "NOT CHECKED: $SCENE names a script that is not registered, so that behaviour was not run." >&2
    echo "Build the plugin beside the program (cmake --build <tree> --target GameScripts) and use --exe on" >&2
    echo "a binary that has GameScripts next to it." >&2
    exit 1
fi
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
invoke_engine --frames "$FRAMES" "${FIXED[@]}" --scene "$SCENE" --replay "$RECORDED"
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

invoke_engine --frames "$FRAMES" "${FIXED[@]}" --scene "$SCENE" --replay "$CORRUPT"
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

# --- the second negative control: a checkpoint in the MIDDLE of the run (HU17, C0) -------------------------------
#
# The control above corrupts the LAST checkpoint, and that one is special: RecordingSession::Step returns false for a tick at
# or past the recording's end BEFORE it compares anything, so the last checkpoint is compared only by RecordingSession::Finish,
# after the loop. The comparison INSIDE the loop - the one every checkpoint but the last goes through, at tick 60 and 120 of
# MainScene - was run by no script: delete it and every control above still passes. So this one rewrites tick 60 (a
# checkpoint the loop reaches with ticks still to run) and requires the replay to fail AT 60, name it, and go on to the end
# of the run, which is what the in-loop compare does.
#
# The guard that keeps only the FIRST divergence (`&& !m_replayDiverged`) needs more than that. Rewriting a RECORDED hash does
# not change the world the replay runs, so the later checkpoints still agree and the guard has nothing to keep out; the app's
# comment ("after a divergence every later checkpoint disagrees as well") is about a world that really differs. So every
# other checkpoint between tick 60 and the last is rewritten too, and exactly one `diverged at tick` tick may be named: tick
# 60. A recording with no second mid-run checkpoint cannot say anything about the guard, and then this says so (the corpus's
# K18b, which rewrites 60 and 120, is the line that holds it).
MID_TICK=60
if grep -qE "^checkpoint ${MID_TICK} " "$RECORDED" && [ "$MID_TICK" != "$TICK" ]; then
    # tick 60 and every checkpoint after it but the last, as " 60 120 " for awk
    MID_TICKS=" $(grep -E '^checkpoint [0-9]+ ' "$RECORDED" | awk -v m="$MID_TICK" -v last="$TICK" '$2 + 0 >= m && $2 != last { printf "%s ", $2 }')"
    MID_COUNT="$(printf '%s' "$MID_TICKS" | wc -w | tr -d ' ')"
    echo "     ... and ${MID_COUNT} in the middle of the run (tick${MID_TICKS% }), which only the loop's own compare sees"
    awk -v ticks="$MID_TICKS" \
        '$1 == "checkpoint" && index(ticks, " " $2 " ") { print "checkpoint " $2 " deadbeefdeadbeef"; next } { print }' \
        "$RECORDED" > "$CORRUPT_MID"
    invoke_engine --frames "$FRAMES" "${FIXED[@]}" --scene "$SCENE" --replay "$CORRUPT_MID"
    if [ "$CODE" -eq 0 ]; then
        cat "$OUT"
        echo "A corrupted MID-RUN checkpoint replayed CLEANLY. The comparison inside the tick loop is not checking anything." >&2
        exit 1
    fi
    MID_REPORTED="$(grep -m 1 'diverged at tick' "$OUT" || true)"
    if ! grep -qE "tick ${MID_TICK}([^0-9]|$)" <<< "$MID_REPORTED"; then
        cat "$OUT"
        echo "Corrupted tick $MID_TICK, got: ${MID_REPORTED:-no divergence line at all}" >&2
        exit 1
    fi
    # Only the FIRST divergence is kept: every line that names a divergence names tick 60 and no later one.
    if [ "$(grep -c 'diverged at tick' "$OUT" || true)" -lt 1 ] || grep 'diverged at tick' "$OUT" | grep -qvE "tick ${MID_TICK}([^0-9]|$)"; then
        cat "$OUT"
        echo "A divergence at a later tick was reported as well as the first: only the first is meant to be kept." >&2
        exit 1
    fi
    echo "     $MID_REPORTED"
    if [ "$MID_COUNT" -lt 2 ]; then
        echo "     (NOT CHECKED here: the first-divergence-kept guard. This recording has one checkpoint between tick $MID_TICK and its last, so there is no second one to rewrite; the corpus's K18b holds it.)"
    fi
else
    echo "     (NOT CHECKED: the mid-run control did not run: this recording has no checkpoint at tick $MID_TICK before its last one)"
    MID_NOT_RUN=1
fi

echo
if [ "${MID_NOT_RUN:-0}" -eq 1 ]; then
    echo "Replay reproduces, and a one-byte change in the LAST checkpoint is caught at the right tick (the middle of the run was NOT CHECKED)."
else
    echo "Replay reproduces, and a one-byte change is caught at the right tick."
fi

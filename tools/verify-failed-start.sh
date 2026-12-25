#!/usr/bin/env bash
#
# Proves an engine that cannot start EXITS, with its error, instead of hanging.
#
# The engine is launched where it cannot find its shaders (an empty working directory), so
# it throws while it builds the renderer - after the job system's workers are up. Until
# 28 November 2026 that left the workers waiting and the process hung at exit in the pool's
# destructor: a script or a CI job waiting on the exit code waited forever, with the real
# error already printed above a prompt that never came back (a failed start of a game
# looked exactly like a slow one).
#
#   tools/verify-failed-start.sh --exe build-check/release/SupersonicEngine [--forward-host build-check/release/tests/replay_stall_host]
#
# --forward-host (HU17, C6) adds a second leg that needs no window: a host that hands its command line straight to a SupersonicApp (replay_stall_host, which is not a
# frozen file) is given `--headless --frames 5`, which the parser accepts and the app's constructor REFUSES as the first statement of its body (LaunchOptions::AppRefusal),
# before the log line and before the job system starts: it must exit 1 inside the limit, print the sentence, and not hang.
#
# Needs somewhere to open a window (a display, or xvfb-run), because the run must get as far
# as the renderer. Exit status is the verdict: 0 when the engine exited 1 inside the limit
# and named the shader; 1 when it hung (a timeout), exited 0, or died of something else.
# It does not check a picture and does not need a GPU's help beyond what the renderer's
# own start asks.

set -euo pipefail

EXE=""
FORWARD=""
LIMIT=60

usage() { sed -n '3,25p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --exe)   EXE="$2"; shift 2 ;;
        --forward-host) FORWARD="$2"; shift 2 ;;
        --limit) LIMIT="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] || { echo "--exe is required" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
[ -x "$EXE" ] || { echo "$EXE is not an executable" >&2; exit 2; }
# The forwarding host, made absolute here for the reason the engine's is: the script changes to a folder of its own before it runs either.
if [ -n "$FORWARD" ]; then
    [ -f "$FORWARD" ] || { echo "$FORWARD is not a file" >&2; exit 2; }
    FORWARD="$(cd "$(dirname "$FORWARD")" && pwd)/$(basename "$FORWARD")"
    [ -x "$FORWARD" ] || { echo "$FORWARD is not an executable" >&2; exit 2; }
fi

DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
cd "$DIR"

# THE FORWARDING LEG: needs no display, since the refusal comes before any window.
if [ -n "$FORWARD" ]; then
    set +e
    timeout "$LIMIT" "$FORWARD" --headless --frames 5 > "$DIR/forward.txt" 2>&1
    fcode=$?
    set -e
    if [ "$fcode" -eq 124 ]; then
        echo "FAIL: --headless handed to a SupersonicApp was still running ${LIMIT} seconds later: the refusal hangs." >&2
        tail -n 5 "$DIR/forward.txt" >&2
        exit 1
    fi
    if ! grep -q -- "--headless needs a SimulationHost" "$DIR/forward.txt"; then
        echo "FAIL: exit code $fcode, and --headless handed to a SupersonicApp did not print the refusal sentence:" >&2
        tail -n 5 "$DIR/forward.txt" >&2
        exit 1
    fi
    if [ "$fcode" -ne 1 ]; then
        echo "FAIL: the refusal was printed and the host exited $fcode, not 1." >&2
        exit 1
    fi
    echo "--headless handed to a SupersonicApp is refused with its sentence, exits 1 inside the limit, and does not hang."
fi

RUN=("$EXE" --hidden --frames 5)
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    command -v xvfb-run >/dev/null 2>&1 || { echo "No display and no xvfb-run: skipped." >&2; exit 0; }
    # -noreset (here and in every script that calls xvfb-run): without it Xvfb resets when the engine leaves and signals the shell that runs xvfb-run, which can
    # interrupt its clean-up so that it exits 5 whatever the command did (measured: 2 of 20 starts, the engine exiting 1 each time).
    RUN=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" "${RUN[@]}")
fi

set +e
timeout "$LIMIT" "${RUN[@]}" > "$DIR/out.txt" 2>&1
code=$?
set -e

if [ "$code" -eq 124 ]; then
    echo "FAIL: the engine was still running ${LIMIT} seconds after a start that cannot succeed: it hangs at exit." >&2
    tail -n 5 "$DIR/out.txt" >&2
    exit 1
fi
if ! grep -q "could not open shader" "$DIR/out.txt"; then
    # No window to open here (a display that is not there fails earlier, and differently).
    echo "FAIL: exit code $code, and the run did not fail on a missing shader as it should have:" >&2
    tail -n 5 "$DIR/out.txt" >&2
    exit 1
fi
if [ "$code" -ne 1 ]; then
    echo "FAIL: the engine named the missing shader and exited $code, not 1." >&2
    exit 1
fi
echo "A start that cannot succeed exits 1 with its error, and does not hang."

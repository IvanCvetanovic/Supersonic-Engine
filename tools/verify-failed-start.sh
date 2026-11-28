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
#   tools/verify-failed-start.sh --exe build-check/release/SupersonicEngine
#
# Needs somewhere to open a window (a display, or xvfb-run), because the run must get as far
# as the renderer. Exit status is the verdict: 0 when the engine exited 1 inside the limit
# and named the shader; 1 when it hung (a timeout), exited 0, or died of something else.
# It does not check a picture and does not need a GPU's help beyond what the renderer's
# own start asks.

set -euo pipefail

EXE=""
LIMIT=60

usage() { sed -n '3,19p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --exe)   EXE="$2"; shift 2 ;;
        --limit) LIMIT="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] || { echo "--exe is required" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
[ -x "$EXE" ] || { echo "$EXE is not an executable" >&2; exit 2; }

DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
cd "$DIR"

RUN=("$EXE" --hidden --frames 5)
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    command -v xvfb-run >/dev/null 2>&1 || { echo "No display and no xvfb-run: skipped." >&2; exit 0; }
    RUN=(xvfb-run -a "${RUN[@]}")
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

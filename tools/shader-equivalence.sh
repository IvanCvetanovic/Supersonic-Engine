#!/usr/bin/env bash
#
# Scratch blobs against committed blobs, by picture: does a compiler that is not the pin draw what the pinned one's bytes
# draw? The cloud's way of earning trust in its scratch compiles (F3). Linux; needs a Vulkan device (lavapipe is one)
# and renders under xvfb-run when there is no DISPLAY. Everything is in tools/shader_equivalence.py, whose header says what
# IDENTICAL, NEAR and DIFFERENT mean and what --control and --base-ref are for.
#
#   bash tools/shader-equivalence.sh --exe build/SupersonicEngine                  AllPasses (40 frames) and MainScene (120)
#   bash tools/shader-equivalence.sh --exe build/SupersonicEngine --all --control  every entry of tests/fixtures/fixtures.json, and the negative control
#   bash tools/shader-equivalence.sh --exe build/SupersonicEngine --base-ref <rev> the differential, when the baseline is DIFFERENT
#
# Exit 0: every row IDENTICAL or NEAR and every side repeats. 1: not. 2: usage.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

python="$(command -v python3 || command -v python || true)"
if [ -z "$python" ]; then
    echo "shader-equivalence: no python3 on PATH" >&2
    exit 2
fi
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then
        exec xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" "$python" -B tools/shader_equivalence.py "$@"
    fi
    echo "shader-equivalence: no DISPLAY and no xvfb-run: nowhere to open a window" >&2
    exit 2
fi
exec "$python" -B tools/shader_equivalence.py "$@"

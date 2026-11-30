#!/usr/bin/env bash
#
# THE PLATFORM'S-WINDOW BUILD OF RunHeadless, syntax-checked here (HU17, C6's fix pass). Not a standing gate (nothing on a desktop builds the branch): a probe.
#
# core/HeadlessRun.cpp has one branch for a build whose window is the platform's (SUPERSONIC_WINDOW_GLFW 0: Android, iOS), which refuses and returns 2. Nothing here builds for
# those targets, so this copies the file with the `#if` forced to that branch and asks g++ and clang++ for `-Wall -Wextra -Wpedantic -fsyntax-only` over it, which is where the
# review found `unused variable 'out'` (an error under SUPERSONIC_WERROR). Expect: no line from either compiler. Run from anywhere; needs the repository's third_party headers.
#
#   docs/planning/2026-11-29-hu17-mutants/c6-nonglfw-probe.sh [<another copy of HeadlessRun.cpp>]     (the control: the file as the stage left it must FAIL)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
T="$(mktemp -d "${TMPDIR:-/tmp}/c6-nonglfw.XXXXXX")"
trap 'rm -rf "$T"' EXIT
sed 's/#if !SUPERSONIC_WINDOW_GLFW/#if 1/' "${1:-$ROOT/src/core/HeadlessRun.cpp}" > "$T/HeadlessRun_nonglfw.cpp"
grep -q '^#if 1$' "$T/HeadlessRun_nonglfw.cpp" || { echo "CONTROL BROKEN: the #if was not forced (the file's wording moved)"; exit 2; }
INC="-I$ROOT/src -I$ROOT/third_party/glm -I$ROOT/third_party/entt-3.13.2/src -I$ROOT/third_party/imgui -I$ROOT/third_party/stb -I$ROOT/third_party/tinygltf"
status=0
for cc in g++ clang++; do
    command -v "$cc" > /dev/null || { echo "NOT CHECKED: no $cc"; continue; }
    out="$("$cc" -std=c++20 -DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DGLM_FORCE_RADIANS -DSUPERSONIC_PLATFORM_LINUX=1 -Wall -Wextra -Wpedantic -fsyntax-only $INC "$T/HeadlessRun_nonglfw.cpp" 2>&1 | grep -E 'warning|error')"
    if [ -n "$out" ]; then echo "FAIL  $cc:"; echo "$out"; status=1; else echo "PASS  $cc: no warning on the platform's-window branch"; fi
done
exit $status

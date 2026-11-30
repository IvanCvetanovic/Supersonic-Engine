#!/usr/bin/env bash
# One C7 mutant against one standing gate (HU17, C7).
#
#   docs/planning/2026-11-29-hu17-mutants/c7-run-mutant.sh <patch file> <step> [extra args of the tool for `corpus`]
#
#   <step> is a step of tools/check.sh (headless, corpus, options, frames) and is run IN THE SCRATCH WORKTREE with this checkout's tools copied over its own, so that the gate
#   that runs is the one of the commit under test and the sources it builds are the mutant's. The tree it builds is CHECK_BUILD_ROOT/release, a symlink to the worktree's build/.
#
#   WT (default /tmp/hu17-mut-c7)           a scratch `git worktree add --detach` of the commit the patches apply to, with a Release tree in build/ already built
#                                           (cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON, then the targets
#                                           of tools/check.sh headless and corpus)
#   CHECK_BUILD_ROOT (default /tmp/c7-mutroot-<step>)
#   EVIDENCE (default /home/user/hu17-base/evidence-c7/mutants)   one folder a patch: patch, log, verdict
#
# Prints one line, `<patch> | <step> | CAUGHT (exit N): <the first failure line>` or `NOT CAUGHT (exit 0)` or `BUILD-FAIL`, and leaves the worktree as it found it. The gate is
# run with SUPERSONIC_REQUIRE_DISPLAY=1, so that a gate that could not run is a failure and never a pass.
set -uo pipefail
PATCH="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
STEP="$2"; shift 2
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
WT="${WT:-/tmp/hu17-mut-c7}"
EVIDENCE="${EVIDENCE:-/home/user/hu17-base/evidence-c7/mutants}"
NAME="$(basename "$PATCH" .patch)"
EV="$EVIDENCE/$NAME"
ROOT_FOR_TREES="${CHECK_BUILD_ROOT:-/tmp/c7-mutroot-$STEP}"
mkdir -p "$EV" "$ROOT_FOR_TREES"
[ -L "$ROOT_FOR_TREES/release" ] || ln -s "$WT/build" "$ROOT_FOR_TREES/release"

cd "$WT" || exit 2
# The subproject trees of `options` are KEPT from one mutant to the next, as an owner's second run finds them: a CMake cache REMEMBERS an option's value from the first configure,
# so a tree kept from a clean run holds SUPERSONIC_BUILD_EDITOR and the others as OFF, and the mutants S1 to S3 (a default that became ON) pass the probe unless the gate itself
# clears those entries. The first version of this runner deleted the trees before every patch, which made S1 to S3 read CAUGHT by a gate that, run twice by a person, was blind to
# them (found by review); `tools/check.sh options` now starts every configure of those trees with `-USUPERSONIC_BUILD_*`, and the runner no longer hides the difference.
reset() { git checkout -q -- src CMakeLists.txt cmake tests 2>/dev/null; git clean -q -fd -- src cmake tests 2>/dev/null; }
reset
# this checkout's gate over the worktree's own: tools, the subproject probe and the shell the steps read
cp -R "$HERE/tools/." "$WT/tools/"
rm -rf "$WT/tests/subproject"; cp -R "$HERE/tests/subproject" "$WT/tests/subproject"
if ! git apply "$PATCH" 2> "$EV/apply.txt"; then echo "$NAME | $STEP | PATCH DOES NOT APPLY: $(head -n 1 "$EV/apply.txt")"; reset; exit 2; fi
cp "$PATCH" "$EV/patch"

# (no `set -e` anywhere: a grep that finds nothing is an answer here, not a reason to end the script before it prints its verdict and resets the worktree)
set +e
if [ "$STEP" = "corpus" ]; then
    # `corpus` is two and a half minutes a run; the tool is run directly with the lines the mutant is for when --only is given
    SUPERSONIC_REQUIRE_DISPLAY=1 CHECK_BUILD_ROOT="$ROOT_FOR_TREES" bash tools/check.sh corpus > "$EV/$STEP.txt" 2>&1
else
    SUPERSONIC_REQUIRE_DISPLAY=1 CHECK_BUILD_ROOT="$ROOT_FOR_TREES" bash tools/check.sh "$STEP" > "$EV/$STEP.txt" 2>&1
fi
code=$?
if grep -qE 'error:|FAILED: ' "$EV/$STEP.txt" && grep -qE 'ninja: build stopped|make.*Error' "$EV/$STEP.txt"; then verdict="BUILD-FAIL"; first="$(grep -m1 -E 'error:' "$EV/$STEP.txt" | cut -c1-160)"
elif [ "$code" -eq 0 ]; then verdict="NOT CAUGHT (exit 0)"; first=""
else
    verdict="CAUGHT (exit $code)"
    # the first line that says why, from the most specific wording to the least: a line of a gate, a table row, a refused pin, a broken control, then whatever the log ends with
    first=""
    for pattern in '^FAIL' '^CONTROL BROKEN' 'trace column other than vp and asp' '^  K[0-9a-z]+ +DIFFERENT' 'SUBPROJECT PROBE' 'options built no' 'a headless line failed' 'a windowed line failed' 'The recorded checkpoints are not the pinned' 'replayed CLEANLY' 'Reported the wrong tick' \
                   'appeared beside' 'did not reproduce' 'CONTROL: ' '^modes: ' 'vp and asp .*DIFFERENT' 'not caught' 'ERROR'; do
        first="$(grep -m1 -E -- "$pattern" "$EV/$STEP.txt" | sed 's/^ *//' | cut -c1-230)"
        [ -z "$first" ] || break
    done
    [ -n "$first" ] || first="$(tail -n 3 "$EV/$STEP.txt" | tr '\n' '|' | cut -c1-230)"
fi
echo "$NAME | $STEP | $verdict${first:+: $first}" | tee "$EV/verdict.txt"
reset

#!/usr/bin/env bash
# One C8 mutant against `tools/check.sh docs` (HU17, C8).
#
#   docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh <patch file>
#
#   WT (default /tmp/hu17-mut-c8)   a scratch `git worktree add --detach` of the commit under test; it needs no build (the docs step reads text)
#   EVIDENCE (default /home/user/hu17-base/evidence-c8/mutants)
#
# Applies the patch in the worktree with THIS checkout's tools copied over its own, runs `tools/check.sh docs`, prints one line (`<patch> | CAUGHT (exit N): <first FAIL line>` or
# `NOT CAUGHT (exit 0)`), and puts the worktree back as it found it.
set -uo pipefail
PATCH="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
WT="${WT:-/tmp/hu17-mut-c8}"
EVIDENCE="${EVIDENCE:-/home/user/hu17-base/evidence-c8/mutants}"
NAME="$(basename "$PATCH" .patch)"
mkdir -p "$EVIDENCE/$NAME"
cd "$WT" || exit 2
git checkout -q -- . 2>/dev/null
cp -R "$HERE/tools/." "$WT/tools/"
if ! git apply "$PATCH" 2> "$EVIDENCE/$NAME/apply.txt"; then echo "$NAME | PATCH DOES NOT APPLY: $(head -n 1 "$EVIDENCE/$NAME/apply.txt")"; git checkout -q -- .; exit 2; fi
bash tools/check.sh docs > "$EVIDENCE/$NAME/docs.txt" 2>&1
code=$?
if [ "$code" -eq 0 ]; then echo "$NAME | NOT CAUGHT (exit 0)"; else echo "$NAME | CAUGHT (exit $code): $(grep -m1 -E '^FAIL' "$EVIDENCE/$NAME/docs.txt" | cut -c1-240)"; fi
git checkout -q -- . 2>/dev/null
git clean -q -fd -- tools 2>/dev/null
exit 0

#!/usr/bin/env bash
# One C8 mutant against `tools/check.sh docs` (HU17, C8).
#
#   docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh <patch file>
#
#   WT (default /tmp/hu17-mut-c8)   a scratch `git worktree add --detach` of the commit under test; it needs no build (the docs step reads text). It must be a git checkout of its OWN, and
#                                   NOT the checkout this script is in: the runner resets it (`git checkout -- .`, `git clean` of tools/) between patches, which in the working checkout would
#                                   discard uncommitted changes and delete untracked files. A WT that is this checkout, a folder inside some other checkout, or no checkout is refused (exit 2).
#   EVIDENCE (default <WT>.evidence, next to the worktree and not inside it)   one folder a patch
#
# Applies the patch in the worktree with THIS checkout's tools copied over its own, runs `tools/check.sh docs`, prints one line (`<patch> | CAUGHT (exit N): <first FAIL line>` or
# `NOT CAUGHT (exit 0)`), and puts the worktree back as it found it.
set -uo pipefail
PATCH="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)"
WT="${WT:-/tmp/hu17-mut-c8}"
refuse() { echo "c8-run-mutant: refused: $1" >&2; echo "  make a scratch worktree of the commit under test:  git worktree add --detach $WT <commit>" >&2; exit 2; }
WT_REAL="$(cd "$WT" 2>/dev/null && pwd -P)" || refuse "WT=$WT is not a folder"
WT_TOP="$(git -C "$WT_REAL" rev-parse --show-toplevel 2>/dev/null)" || refuse "WT=$WT is not inside a git checkout"
WT_TOP="$(cd "$WT_TOP" && pwd -P)"
[ "$WT_TOP" != "$HERE" ] || refuse "WT=$WT is the checkout this script is in (the reset below would discard its uncommitted changes)"
[ "$WT_TOP" = "$WT_REAL" ] || refuse "WT=$WT is a folder inside the checkout $WT_TOP, not a checkout of its own"
WT="$WT_REAL"
EVIDENCE="${EVIDENCE:-$WT.evidence}"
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

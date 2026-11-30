#!/usr/bin/env bash
# The guard of c8-run-mutant.sh against a WT that is not a scratch worktree (HU17, C8 fix pass).
#
#   docs/planning/2026-11-29-hu17-mutants/c8fix-runner-guard-probe.sh [runner]      (default: the c8-run-mutant.sh beside this file)
#
# The runner resets its worktree between patches (`git checkout -- .`, `git clean -fd -- tools`). Pointed at a working checkout (WT is documented as overridable) it discards
# uncommitted changes and deletes untracked files. This probe makes a THROWAWAY clone of this repository, plants an uncommitted change and an untracked file in it, and runs
# the runner with WT set to (1) the clone itself, which has to be refused with the planted work still there, (2) a folder inside it, (3) a folder that is no checkout, (4) a
# folder that is not there, and then (5) with a real linked worktree, which has to be ACCEPTED (a guard that refuses everything is no guard). The real checkout is never a WT here.
# Given the runner as it was before the fix (`git show a48a70d:docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh > old.sh`), (1) loses the planted work and the probe says so.
# Exit 0 when every case held, 1 otherwise.
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)"
RUNNER="${1:-$HERE/docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh}"
RUNNER="$(cd "$(dirname "$RUNNER")" && pwd -P)/$(basename "$RUNNER")"
T="$(mktemp -d "${TMPDIR:-/tmp}/c8-guard-probe.XXXXXX")"
trap 'rm -rf "$T"' EXIT
fail=0
say() { echo "$*"; }
git clone -q --local "$HERE" "$T/co" || { echo "could not clone $HERE" >&2; exit 2; }
SUB=docs/planning/2026-11-29-hu17-mutants
mkdir -p "$T/co/$SUB"
cp "$RUNNER" "$T/co/$SUB/c8-run-mutant.sh"
: > "$T/empty.patch"     # applies to nothing: the runner has reset its worktree by the time it says so, which is the point
plant() { printf '\nPLANTED UNCOMMITTED LINE\n' >> "$T/co/README.md"; echo planted > "$T/co/tools/planted-untracked.txt"; }
planted() { grep -q 'PLANTED UNCOMMITTED LINE' "$T/co/README.md" && [ -f "$T/co/tools/planted-untracked.txt" ]; }
run() { ( cd "$T" && WT="$1" EVIDENCE="$T/ev" bash "$T/co/$SUB/c8-run-mutant.sh" "$T/empty.patch" ) 2>&1; }

plant
out="$(run "$T/co")"; code=$?
if [ "$code" = "2" ] && grep -q 'refused' <<< "$out" && planted; then say "held: WT is the checkout the runner is in: refused, the planted work is still there"
else say "FAILED: WT is the checkout itself (exit $code; planted work $(planted && echo kept || echo LOST)): $out"; fail=1; fi

plant
out="$(run "$T/co/docs")"; code=$?
if [ "$code" = "2" ] && grep -q 'refused' <<< "$out" && planted; then say "held: WT is a folder inside a checkout: refused"
else say "FAILED: WT inside a checkout (exit $code): $out"; fail=1; fi

mkdir "$T/plain"
out="$(run "$T/plain")"; code=$?
if [ "$code" = "2" ] && grep -q 'refused' <<< "$out"; then say "held: WT is a folder that is no checkout: refused"
else say "FAILED: WT is no checkout (exit $code): $out"; fail=1; fi

out="$(run "$T/not-there")"; code=$?
if [ "$code" = "2" ] && grep -q 'refused' <<< "$out"; then say "held: WT does not exist: refused"
else say "FAILED: WT not there (exit $code): $out"; fail=1; fi

git -C "$T/co" worktree add -q --detach "$T/wt" HEAD 2>/dev/null
out="$(run "$T/wt")"; code=$?
if ! grep -q 'refused' <<< "$out" && grep -q 'PATCH DOES NOT APPLY' <<< "$out" && planted; then say "held: a real linked worktree is accepted (and the checkout it came from is untouched)"
else say "FAILED: a real worktree was not accepted (exit $code): $out"; fail=1; fi

[ "$fail" -eq 0 ] && say "the runner's guard held in every case." || say "the runner's guard did NOT hold."
exit "$fail"

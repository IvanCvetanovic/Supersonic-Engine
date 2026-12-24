#!/usr/bin/env bash
#
# THE COMMAND LINE THAT PACKAGES A GAME, run for real (S33).
#
#   tools/verify-package.sh --exe <SupersonicEngine> [--work <folder>]
#
# Run from the repository root's checkout; every case works in a scratch folder under build-check/ (or --work), never in the
# checkout itself. It needs the Vulkan loader for the binary to start, and no device or window but for the launch leg.
#
# Exit status: 0 held; 1 a failure or a CONTROL BROKEN; 2 a usage error; 77 the launch leg was NOT CHECKED (no display and no
# xvfb-run) and everything else held. SUPERSONIC_REQUIRE_DISPLAY=1 makes that a failure.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXE=""
WORK=""

while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --work) WORK="${2:?--work needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] || { echo "usage: tools/verify-package.sh --exe <SupersonicEngine> [--work <folder>]" >&2; exit 2; }
[ -x "$EXE" ] || { echo "no program at $EXE" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"

if [ -z "$WORK" ]; then
    mkdir -p "$ROOT/build-check"
    WORK="$(mktemp -d "$ROOT/build-check/package.XXXXXX")"
    trap 'rm -rf "$WORK"' EXIT
else
    mkdir -p "$WORK"
fi
WORK="$(cd "$WORK" && pwd)"

failed=0
pass() { echo "held: $*"; }
fail() { echo "FAILED: $*"; failed=1; }

# ---------------------------------------------------------------------------------------------------------------------------
# --import-assets runs only on a command line that parses: a line with a word the program does not know writes nothing.

project="$WORK/import"
rm -rf "$project"
mkdir -p "$project/assets/textures"
cp "$ROOT/tests/fixtures/ui/pixel8.png" "$project/assets/textures/one.png"
( cd "$project" && timeout 120 "$EXE" --import-assets --bogus ) >"$WORK/import.out" 2>"$WORK/import.err"
status=$?
if [ "$status" -ne 1 ]; then
    fail "--import-assets --bogus exits $status, not 1"
elif [ -e "$project/assets/textures/one.png.meta" ]; then
    fail "--import-assets --bogus wrote a .meta"
elif ! grep -q -- "--bogus" "$WORK/import.err"; then
    fail "--import-assets --bogus does not name --bogus on stderr"
else
    pass "--import-assets --bogus is refused with 1, naming --bogus, and mints nothing"
fi
# The control: the same project, the line that parses, mints the .meta the case above looks for.
( cd "$project" && timeout 120 "$EXE" --import-assets ) >"$WORK/import2.out" 2>"$WORK/import2.err"
status=$?
if [ "$status" -ne 0 ] || [ ! -e "$project/assets/textures/one.png.meta" ]; then
    fail "CONTROL BROKEN: --import-assets alone exits $status and mints $(ls "$project/assets/textures" | tr '\n' ' ')"
else
    pass "control: --import-assets alone mints the .meta"
fi

if [ "$failed" -ne 0 ]; then exit 1; fi
exit 0

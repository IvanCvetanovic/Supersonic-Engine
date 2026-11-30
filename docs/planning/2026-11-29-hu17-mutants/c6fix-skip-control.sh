#!/usr/bin/env bash
#
# A CASE THAT COULD NOT RUN READS AS SKIPPED, not as a pass (HU17, C6's fix pass). The control of tests/TestHarness.hpp's notChecked and of SKIP_RETURN_CODE 77 on test_simdriver and
# test_hotreload: the exit status each suite has where one of its legs cannot run, read off real processes.
#
#   docs/planning/2026-11-29-hu17-mutants/c6fix-skip-control.sh <build tree>      (run from the repository root; the tree is built)
#
#   test_simdriver beside a plugin            0   (every case ran)
#   test_simdriver in a folder with no plugin 77  and a `SKIPPED:` line naming the two plugin cases
#   test_hotreload as root                    77  and a `SKIPPED:` line (the contrast with the copying path cannot be made by a privileged process)
#   test_hotreload as an unprivileged user    0   (every case ran; needs setpriv and a tree that other users can read)
# Prints one PASS or FAIL line per row and exits non-zero if a row failed; a row that cannot be made says NOT CHECKED (and is not counted as a pass).
set -uo pipefail
B="${1:?usage: c6fix-skip-control.sh <build tree>}"
B="$(cd "$B" && pwd)"
T="$(mktemp -d "${TMPDIR:-/tmp}/c6fix-skip.XXXXXX")"
trap 'rm -rf "$T"' EXIT
fails=0
row() { # <label> <want exit> <needle in stdout or -> <command...>
    local label="$1" want="$2" needle="$3"; shift 3
    "$@" > "$T/out.txt" 2>&1; local code=$?
    if [ "$code" = "$want" ] && { [ "$needle" = "-" ] || grep -qF -- "$needle" "$T/out.txt"; }; then echo "PASS  $label (exit $code)"; else echo "FAIL  $label: exit $code (wanted $want), needle '$needle' $(grep -qF -- "$needle" "$T/out.txt" && echo found || echo missing)"; fails=$((fails + 1)); fi
}
[ -x "$B/tests/test_simdriver" ] || { echo "no $B/tests/test_simdriver: build the tree first"; exit 2; }

# THE HARNESS'S OWN ROWS: four tiny suites built from tests/TestHarness.hpp alone, because no suite of the engine has BOTH a failure and a case that did not run (the rule
# "a failure beats a skip" would be unread), and none runs short and skips together. Each is one `main` over the harness's own TEST_MAIN.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
# the harness of the TREE under test (a mutant's tree has its own tests/TestHarness.hpp), else of this checkout
SRC="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$B/CMakeCache.txt" 2> /dev/null)"; [ -f "$SRC/tests/TestHarness.hpp" ] || SRC="$ROOT"
harness_row() { # <label> <want exit> <needle or -> <body of runTests> <floor>
    local label="$1" want="$2" needle="$3" body="$4" floor="$5"
    printf '#include "TestHarness.hpp"\nstatic void runTests() {\n%s\n}\nTEST_MAIN("harness_probe", %s)\n' "$body" "$floor" > "$T/probe.cpp"
    if ! c++ -std=c++20 -I"$SRC/tests" "$T/probe.cpp" -o "$T/probe" 2> "$T/probe-build.txt"; then echo "FAIL  $label: the probe did not build: $(head -2 "$T/probe-build.txt")"; fails=$((fails + 1)); return; fi
    row "$label" "$want" "$needle" "$T/probe"
}
harness_row "harness: no leg skipped, no failure ends 0"                          0  "harness_probe: 2 checks, 0 failures" '    CHECK(true); CHECK(true);' 1
harness_row "harness: a leg not run, nothing else wrong, ends 77 and says so"     77 "SKIPPED: harness_probe passed every check it made, but 1 case(s) could not run here" '    CHECK(true); ::test::notChecked("a leg");' 1
harness_row "harness: a not-checked leg counts as ONE check"                      77 "harness_probe: 1 checks, 0 failures" '    ::test::notChecked("a leg");' 1
harness_row "harness: a failure beats a skip (ends 1)"                            1  "harness_probe: 2 checks, 1 failures" '    CHECK(false); ::test::notChecked("a leg");' 1
harness_row "harness: a short count beats a skip (ends 1)"                        1  "the suite skipped work" '    ::test::notChecked("a leg");' 5

if [ -e "$B/tests/GameScripts.so" ] || [ -e "$B/tests/GameScripts.dll" ] || [ -e "$B/tests/libGameScripts.so" ]; then
    row "test_simdriver beside a plugin" 0 "checks, 0 failures" "$B/tests/test_simdriver"
else
    echo "NOT CHECKED: no GameScripts beside $B/tests/test_simdriver, so the 'beside a plugin' row cannot be made (this tree has none)"
fi
mkdir -p "$T/bare" && cp "$B/tests/test_simdriver" "$T/bare/"
row "test_simdriver in a folder with no plugin" 77 "SKIPPED: test_simdriver passed every check it made, but 2 case(s) could not run here" "$T/bare/test_simdriver"

if [ "$(id -u)" = 0 ]; then
    row "test_hotreload as root" 77 "SKIPPED: test_hotreload passed every check it made, but 1 case(s) could not run here" "$B/tests/test_hotreload"
    if command -v setpriv > /dev/null && [ -x "$B/tests/test_hotreload" ] && setpriv --reuid=65534 --regid=65534 --clear-groups test -r "$B/tests/test_hotreload" 2> /dev/null; then
        chmod 755 "$T" && mkdir -p "$T/scratch" && chmod 777 "$T/scratch"   # mktemp makes a private folder, and the other user must be able to reach its scratch
        row "test_hotreload as an unprivileged user" 0 "checks, 0 failures" setpriv --reuid=65534 --regid=65534 --clear-groups env TMPDIR="$T/scratch" "$B/tests/test_hotreload"
    else
        echo "NOT CHECKED: no setpriv, or the build tree is not readable by another user: the unprivileged row was not made"
    fi
else
    row "test_hotreload as an unprivileged user" 0 "checks, 0 failures" "$B/tests/test_hotreload"
    echo "NOT CHECKED: this is not root, so the privileged row (77) was not made"
fi
echo
if [ $fails -eq 0 ]; then echo "every row that could be made held."; else echo "$fails row(s) FAILED."; fi
exit $(( fails > 0 ? 1 : 0 ))

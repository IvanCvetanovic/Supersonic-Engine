#!/usr/bin/env bash
#
# Proves the crowd's animation budget (HS14) in the picture and through the real app: sharing identical poses, posing on the job system and holding the units out
# of view draw exactly what the unbudgeted run draws, and quantised, spread phases draw something else (the control). The suite (tests/test_animbudget.cpp) holds the
# matrices; only the app has the renderer that publishes what it saw and gathers the palette the GPU reads.
#
#   tools/verify-anim-budget.sh --exe build-check/release/tests/anim_budget_host
#
#   `anim_budget_host` (tests/anim_budget_host.cpp) is the real app as a packaged game on tests/smoke/anim_budget.scene (eight towers in view in two clock groups and
#   six far to the side whose shadows nothing sees), with the budget set from the environment. Each run is a hidden window of 640x360, 40 frames at --fixed-step, its
#   last frame written to a PNG. Every run must exit 0 and print the host's totals and the engine's "Skinned matrices" count, which says how much of the palette it used:
#   (1) UNBUDGETED, twice: 14 units x 100 joints = 1400 matrices, nothing shared or held, and the same picture both times.
#   (2) SHARED: the same picture, 400 matrices, shared > 0.
#   (3) SHARED on the job system: the same picture, parallel > 0.
#   (4) HELD out of view (every 0th frame): the same picture, held > 0.
#   (5) ALL three: the same picture.
#   (6) CONTROL, quantised and spread phases: a DIFFERENT picture (the comparison can see the poses).
#   Stand-ins that must fail the checks: one that exits 1, one that prints nothing, one that shares nothing when asked to, and a picture of 700 bytes.
#
# Needs a window (a display, or xvfb-run: it wraps the host in xvfb-run when there is none); with neither it says NOT CHECKED and exits 77 (a failure under
# SUPERSONIC_REQUIRE_DISPLAY=1). Runs from the repository root. Under a minute on lavapipe.
# Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-anim-budget.sh --exe <anim_budget_host>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."
[ -f tests/smoke/anim_budget.scene ] || { echo "missing tests/smoke/anim_budget.scene (python3 tools/make_crowd_rig.py --budget)" >&2; exit 1; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/anim-budget.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 300)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 300)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else
        echo "NOT CHECKED - no DISPLAY and no xvfb-run: the animation budget's picture was not rendered. This is not a pass."
        [ "${SUPERSONIC_REQUIRE_DISPLAY:-0}" = "1" ] && exit 1
        exit 77
    fi
fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

RUN_CODE=0
# run <program> <name> [VAR=value ...]: the variables are the host's budget.
run() {
    local program="$1" name="$2" runner=()
    shift 2
    [ "$program" = "$EXE" ] && runner=(${RUNNER[@]+"${RUNNER[@]}"})   # a stand-in opens no window
    env -u SUPERSONIC_ANIMBUDGET_HOST_SHARE -u SUPERSONIC_ANIMBUDGET_HOST_BUCKETS -u SUPERSONIC_ANIMBUDGET_HOST_SPREAD \
        -u SUPERSONIC_ANIMBUDGET_HOST_OFFSCREEN -u SUPERSONIC_ANIMBUDGET_HOST_PARALLEL -u SUPERSONIC_ANIMBUDGET_HOST_TIER "$@" \
        ${runner[@]+"${runner[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --frames 40 --fixed-step --window 640x360 --screenshot "$WORK/$name.png" > "$WORK/$name.log" 2>&1
    RUN_CODE=$?
}

# total <log> <evaluated|shared|held|parallel>; matrices <log>
total() { sed -n "s/^\[AnimBudgetHost\] .*[[:space:]]$2=\([0-9][0-9]*\).*/\1/p" "$1" | head -n 1; }
matrices() { sed -n 's/^  Skinned matrices: \([0-9][0-9]*\) .*/\1/p' "$1" | head -n 1; }

MIN_PICTURE_BYTES=10000
picture_problem() { if [ ! -f "$1" ]; then echo "no picture; "; elif [ "$(wc -c < "$1")" -lt "$MIN_PICTURE_BYTES" ]; then echo "only $(wc -c < "$1") bytes of picture; "; fi; }

# judge <name> <exit code> <matrices> <shared: 0|+> <held: 0|+> <parallel: 0|+>: prints what is wrong, nothing when it is right
judge() {
    local name="$1" code="$2" wanted="$3" log="$WORK/$1.log" key want got
    [ "$code" -eq 0 ] || echo "exit status $code; "
    picture_problem "$WORK/$name.png"
    got="$(matrices "$log")"
    [ "$got" = "$wanted" ] || echo "Skinned matrices ${got:-missing}, not $wanted; "
    shift 3
    for key in shared held parallel; do
        want="$1"
        shift
        got="$(total "$log" "$key")"
        if [ -z "$got" ]; then echo "no $key total; "
        elif [ "$want" = "0" ] && [ "$got" -ne 0 ]; then echo "$key $got, not 0; "
        elif [ "$want" = "+" ] && [ "$got" -eq 0 ]; then echo "$key 0, not above it; "
        fi
    done
}

check() {
    local label="$1" name="$2" code="$3" problems
    shift 3
    problems="$(judge "$name" "$code" "$@")"
    if [ -n "$problems" ]; then fail "$label: $problems"; else echo "ok   $label: $(grep -m1 '^\[AnimBudgetHost\]' "$WORK/$name.log" | sed 's/^\[AnimBudgetHost\] //'), $(matrices "$WORK/$name.log") matrices"; fi
}

same_picture() {
    local label="$1" name="$2"
    cmp -s "$WORK/off.png" "$WORK/$name.png" || fail "$label: the picture differs from the unbudgeted one ($(cmp "$WORK/off.png" "$WORK/$name.png" 2>&1 | head -n 1))"
}

run "$EXE" off;    check "(1) UNBUDGETED" off "$RUN_CODE" 1400 0 0 0
run "$EXE" off2;   check "(1) UNBUDGETED again" off2 "$RUN_CODE" 1400 0 0 0
same_picture "(1) the unbudgeted run twice" off2

run "$EXE" share SUPERSONIC_ANIMBUDGET_HOST_SHARE=1
check "(2) SHARED" share "$RUN_CODE" 400 + 0 0
same_picture "(2) SHARED" share
run "$EXE" parallel SUPERSONIC_ANIMBUDGET_HOST_SHARE=1 SUPERSONIC_ANIMBUDGET_HOST_PARALLEL=1
check "(3) SHARED on the job system" parallel "$RUN_CODE" 400 + 0 +
same_picture "(3) SHARED on the job system" parallel
run "$EXE" held SUPERSONIC_ANIMBUDGET_HOST_OFFSCREEN=0
check "(4) HELD out of view" held "$RUN_CODE" 1400 0 + 0
same_picture "(4) HELD out of view" held
run "$EXE" all SUPERSONIC_ANIMBUDGET_HOST_SHARE=1 SUPERSONIC_ANIMBUDGET_HOST_PARALLEL=1 SUPERSONIC_ANIMBUDGET_HOST_OFFSCREEN=0
check "(5) ALL three" all "$RUN_CODE" 400 + + +
same_picture "(5) ALL three" all

run "$EXE" quantised SUPERSONIC_ANIMBUDGET_HOST_SHARE=1 SUPERSONIC_ANIMBUDGET_HOST_BUCKETS=3 SUPERSONIC_ANIMBUDGET_HOST_SPREAD=1
check "(6) CONTROL quantised" quantised "$RUN_CODE" 300 + 0 0
if [ -f "$WORK/off.png" ] && [ -f "$WORK/quantised.png" ] && cmp -s "$WORK/off.png" "$WORK/quantised.png"; then
    broken "(6) quantised, spread phases draw the unbudgeted picture: the comparison cannot see a pose"
else
    echo "ok   (6) CONTROL: quantised and spread phases draw another picture"
fi

# ---- Stand-ins (each must FAIL its check, or the check cannot fail)
make_stand_in() {
    local path="$1" code="$2"; shift 2
    { echo '#!/usr/bin/env bash'; for line in "$@"; do printf 'echo %q\n' "$line"; done
      # Its last argument is the picture's path: a real picture, so that only what it says can fail it.
      echo 'for last in "$@"; do :; done'; printf 'cp %q "$last" 2>/dev/null\n' "$WORK/off.png"; echo "exit $code"; } > "$path"
    chmod +x "$path"
}
TOTALS='[AnimBudgetHost] passes=40 evaluated=1 shared=1 held=0 parallel=0'
make_stand_in "$WORK/good" 0 '  Skinned matrices: 400 (worst 400)' "$TOTALS"
make_stand_in "$WORK/exits-1" 1 '  Skinned matrices: 400 (worst 400)' "$TOTALS"
make_stand_in "$WORK/silent" 0
make_stand_in "$WORK/shares-nothing" 0 '  Skinned matrices: 1400 (worst 1400)' '[AnimBudgetHost] passes=40 evaluated=1 shared=0 held=0 parallel=0'
run "$WORK/good" c
[ -z "$(judge c "$RUN_CODE" 400 + 0 0)" ] || broken "the stand-in 'good' fails: $(judge c "$RUN_CODE" 400 + 0 0)"
for control in exits-1 silent shares-nothing; do
    rm -f "$WORK/c.png" "$WORK/c.log"
    run "$WORK/$control" c
    [ -n "$(judge c "$RUN_CODE" 400 + 0 0)" ] || broken "the stand-in '$control' passes the SHARED check"
done
head -c 700 /dev/zero > "$WORK/sliver.png"
[ -n "$(picture_problem "$WORK/sliver.png")" ] || broken "a 700-byte file passes as a picture of the scene"
[ -n "$(picture_problem "$WORK/nonexistent.png")" ] || broken "a missing file passes as a picture of the scene"
[ "$BROKEN" -eq 0 ] && echo "ok   controls: the stand-ins and the pictures that must fail do"

[ "$BROKEN" -eq 0 ] || exit 1
[ "$FAILED" -eq 0 ] || exit 1
echo "verify-anim-budget: sharing, jobs and holding draw the unbudgeted picture; quantised phases do not"
exit 0

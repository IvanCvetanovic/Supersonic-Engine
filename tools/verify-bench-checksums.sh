#!/usr/bin/env bash
#
# physics_bench's four checksums, held to the recorded ones; and with --suite audio, audio_bench's one (the mixer's default mix).
#
#   tools/verify-bench-checksums.sh --exe build-check/speed/tools/bench/physics_bench
#   tools/verify-bench-checksums.sh --selftest --exe build-check/speed/tools/bench/physics_bench
#   tools/verify-bench-checksums.sh --selftest --suite audio --exe build-check/speed/tools/bench/audio_bench
#
# `tools/bench/audio_bench` (card HK17) mixes 64 looping voices for ten seconds and prints a checksum of the float output of its
# `default` scene: the mix as every game has it, with no duck rule and the limiter off. No feature of the mixer may move it. The value
# was recorded before HK17 touched the mixer, and is the same on GCC 13.3 and Clang 18.1.3 (x86-64). Its other rows are printed for
# their cost and held by nothing.
# `tools/bench/physics_bench` steps four synthetic worlds (a stack of boxes, spheres under rays and overlaps, chains on distance joints,
# kinematic platforms across static triggers over dynamic boxes) and prints a bitwise checksum of what the solver left (it prints two more
# lines, `exact` and `casts`, for the query layer and the shape casts: their checksums are of what a query returned, and are held by nothing here). The timings may
# move with a change; the CHECKSUMS may not unless the change is meant to move the solver, and then the old and the new value go in
# UPGRADING.md in the same commit. Until S1's review pass they lived only in prose (the card, the handoff, UPGRADING), so nothing
# but a person with the numbers in hand noticed a later change that moved one: the only automated before/after oracle for a kinematic
# body against a static trigger (the pair rule S1 added) was a test that compared the new code with ITSELF.
#
# The values below were recorded on the unmodified solver (stacks, queries, chains) and on the old pair rule's solver (triggers), GCC 13.3,
# Release, and are the same on Clang 18.1.3: S1's review pass found that `queries` differed (8e644dd8cb1f3060 against cbcced82187a528c) because the
# bench's own scene was built from an argument list whose evaluation order is unspecified, drew its numbers into locals in the order GCC used,
# and the two compilers now build one scene. MSVC has not been run: a difference there is a finding to read, never a value to move.
#
# Exit 0: all four equal. 1: one differs or is missing (the line says which). 2: usage. --selftest runs the check against stand-ins that
# must FAIL (a changed digit, a missing scene, no output at all), because a gate that cannot fail is the failure this repository has shipped
# before, and then against the real program, which must pass.

set -euo pipefail

exe=""
selftest=0
suite=physics
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) exe="${2:?--exe needs a path}"; shift 2 ;;
        --selftest) selftest=1; shift ;;
        --suite) suite="${2:?--suite needs physics or audio}"; shift 2 ;;
        -h|--help) echo "usage: tools/verify-bench-checksums.sh [--selftest] [--suite physics|audio] --exe <bench>"; exit 0 ;;
        *) echo "verify-bench-checksums: unknown argument: $1" >&2; exit 2 ;;
    esac
done
case "$suite" in
    physics) bench=physics_bench; EXPECT_NAMES=(stacks queries chains triggers)
             EXPECT_SUMS=(d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa 3c82297a7731e98e) ;;
    audio)   bench=audio_bench; EXPECT_NAMES=(default)
             EXPECT_SUMS=(8f1126a66aded9a0) ;;
    *) echo "verify-bench-checksums: unknown suite: $suite (physics or audio)" >&2; exit 2 ;;
esac
[ -n "$exe" ] || { echo "verify-bench-checksums: --exe <$bench> is required" >&2; exit 2; }
[ -x "$exe" ] || { echo "verify-bench-checksums: $exe is not an executable (build the $bench target with -DSUPERSONIC_BUILD_BENCHMARKS=ON)" >&2; exit 2; }

# check <program>: runs it and compares each scene's checksum. Prints one line per scene and a verdict; returns 0 or 1.
check() {
    local program="$1" out status=0 i name want got
    if ! out="$("$program" 2>&1)"; then
        echo "verify-bench-checksums: $program exited non-zero" >&2
        printf '%s\n' "$out" | tail -n 5 >&2
        return 1
    fi
    for i in "${!EXPECT_NAMES[@]}"; do
        name="${EXPECT_NAMES[$i]}"
        want="${EXPECT_SUMS[$i]}"
        got="$(printf '%s\n' "$out" | sed -n "s/^${name}[[:space:]].*checksum \([0-9a-f]\{16\}\).*/\1/p" | head -n 1)"
        if [ -z "$got" ]; then
            echo "  $name: NO CHECKSUM LINE (expected $want)"
            status=1
        elif [ "$got" != "$want" ]; then
            echo "  $name: $got, recorded $want: DIFFERENT"
            status=1
        else
            echo "  $name: $got equal"
        fi
    done
    return "$status"
}

if [ "$selftest" -eq 1 ]; then
    scratch="$(mktemp -d)"
    trap 'rm -rf "$scratch"' EXIT
    # Real output, once, so that the stand-ins differ from it in exactly one way each.
    "$exe" > "$scratch/real.txt"
    mk() {   # mk <name> <sed script>: a program that prints the real output through sed
        printf '#!/usr/bin/env bash\nsed %q "%s"\n' "$2" "$scratch/real.txt" > "$scratch/$1"
        chmod +x "$scratch/$1"
    }
    last=$((${#EXPECT_NAMES[@]} - 1))
    lastSum="${EXPECT_SUMS[$last]}"
    changed="${lastSum%?}"
    if [ "${lastSum: -1}" = "f" ]; then changed="${changed}e"; else changed="${changed}f"; fi
    mk digit "s/checksum $lastSum/checksum $changed/"
    mk missing "/^${EXPECT_NAMES[$last]}[[:space:]]/d"
    mk empty "d"
    mk first "s/checksum ${EXPECT_SUMS[0]}/checksum 0000000000000000/"
    for control in digit missing empty first; do
        if check "$scratch/$control" > "$scratch/$control.out" 2>&1; then
            echo "verify-bench-checksums: CONTROL BROKEN: the stand-in '$control' passed the check, so the check cannot fail" >&2
            cat "$scratch/$control.out" >&2
            exit 1
        fi
        echo "control '$control': failed as it must"
    done
    printf '#!/usr/bin/env bash\nexit 3\n' > "$scratch/crash"
    chmod +x "$scratch/crash"
    if check "$scratch/crash" > /dev/null 2>&1; then
        echo "verify-bench-checksums: CONTROL BROKEN: a program that exits non-zero passed" >&2
        exit 1
    fi
    echo "control 'crash': failed as it must"
fi

echo "$bench: its checksums against the recorded ones"
if check "$exe"; then
    echo "$bench: every checksum (${#EXPECT_NAMES[@]}) equals the recorded one"
else
    echo "$bench: a checksum moved. If the change is meant to move it (the solver, or the default mix), the old and the new value go in UPGRADING.md and in this file, in the commit that moves it; otherwise the change is wrong." >&2
    exit 1
fi

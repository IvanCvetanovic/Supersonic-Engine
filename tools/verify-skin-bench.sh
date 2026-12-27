#!/usr/bin/env bash
#
# skin_bench's checksums, held (HK1, step 2).
#
#   tools/verify-skin-bench.sh --exe build-check/speed/tools/bench/skin_bench
#   tools/verify-skin-bench.sh --selftest --exe build-check/speed/tools/bench/skin_bench
#
# `tools/bench/skin_bench` poses, gathers and signs crowds of 100 to 2,000 skinned units and times it; the timings are a number to read and are
# never looked at here. What is looked at is what the work LEFT: the bytes of the gathered palettes and, on top of them, the shadow pass
# signatures. Three things are held, and each has a stand-in that fails it (--selftest):
#
#   * a second run prints the same total checksum (the work is a function of the scene);
#   * a run with `--vary`, which moves one keyframe, prints a DIFFERENT one (a checksum of nothing that moves would pass the other two);
#   * the checksum of the palettes alone equals the recorded one, so that two compilers, or a changed gather, are held to one answer.
#
# The recorded value was made with GCC 13.3, Release, and is the same on Clang 18.1.3. MSVC has not been run: a difference there is a finding to
# read (glm's float maths), never a value to move. A change that is meant to move the palettes records the new value here in the commit that
# moves it, with the reason.
#
# Exit 0: all held. 1: one failed (the line says which). 2: usage.

set -euo pipefail

EXPECT_PALETTE=5b74c16511d4e226

exe=""
selftest=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) exe="${2:?--exe needs a path}"; shift 2 ;;
        --selftest) selftest=1; shift ;;
        -h|--help) echo "usage: tools/verify-skin-bench.sh [--selftest] --exe <skin_bench>"; exit 0 ;;
        *) echo "verify-skin-bench: unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$exe" ] || { echo "verify-skin-bench: --exe <skin_bench> is required" >&2; exit 2; }
[ -x "$exe" ] || { echo "verify-skin-bench: $exe is not an executable (build the skin_bench target with -DSUPERSONIC_BUILD_BENCHMARKS=ON)" >&2; exit 2; }

# field <text> <name>: the hex value of the line "<name> checksum <16 hex digits>", empty when there is none. A Windows build ends the line with CR LF.
field() {
    printf '%s\n' "$1" | tr -d '\r' | sed -n "s/^$2 checksum \([0-9a-f]\{16\}\)$/\1/p" | head -n 1
}

# check <program>: runs it three times (twice plain, once varied). Prints what it holds; returns 0 or 1.
check() {
    local program="$1" first second varied status=0 a b c p
    if ! first="$("$program" --rounds 1 2>&1)" || ! second="$("$program" --rounds 1 2>&1)" || ! varied="$("$program" --rounds 1 --vary 2>&1)"; then
        echo "verify-skin-bench: $program exited non-zero" >&2
        return 1
    fi
    a="$(field "$first" total)"; b="$(field "$second" total)"; c="$(field "$varied" total)"; p="$(field "$first" palette)"
    if [ -z "$a" ] || [ -z "$b" ] || [ -z "$c" ] || [ -z "$p" ]; then
        echo "  a checksum line is missing"
        return 1
    fi
    if [ "$a" = "$b" ]; then
        echo "  a repeat: $a equal"
    else
        echo "  a repeat: $a then $b: DIFFERENT"
        status=1
    fi
    if [ "$a" != "$c" ]; then
        echo "  one keyframe moved: $c, not $a, as it must"
    else
        echo "  one keyframe moved: the checksum did NOT move"
        status=1
    fi
    if [ "$p" = "$EXPECT_PALETTE" ]; then
        echo "  palettes: $p equal to the recorded one"
    else
        echo "  palettes: $p, recorded $EXPECT_PALETTE: DIFFERENT"
        status=1
    fi
    return "$status"
}

if [ "$selftest" -eq 1 ]; then
    scratch="$(mktemp -d)"
    trap 'rm -rf "$scratch"' EXIT
    real_total="$(field "$("$exe" --rounds 1)" total)"
    real_varied="$(field "$("$exe" --rounds 1 --vary)" total)"
    [ -n "$real_total" ] && [ -n "$real_varied" ] || { echo "verify-skin-bench: CONTROL BROKEN: the real program printed no checksum" >&2; exit 1; }

    # Stand-ins: each differs from the real program in exactly one way.
    stand_in() {   # stand_in <name> <script body>
        printf '#!/usr/bin/env bash\n%s\n' "$2" > "$scratch/$1"
        chmod +x "$scratch/$1"
    }
    plain="printf 'palette checksum %s\ntotal checksum %s\n' $EXPECT_PALETTE"
    stand_in constant "$plain $real_total"                                                              # ignores --vary
    stand_in random   "$plain \"\$(head -c 8 /dev/urandom | od -An -tx1 | tr -d ' \n')\""                # a new total each run
    stand_in palette  "case \"\$*\" in *--vary*) t=$real_varied;; *) t=$real_total;; esac; printf 'palette checksum 0000000000000000\ntotal checksum %s\n' \"\$t\""
    stand_in silent   "exit 0"
    stand_in crash    "exit 3"
    for control in constant random palette silent crash; do
        if check "$scratch/$control" > "$scratch/$control.out" 2>&1; then
            echo "verify-skin-bench: CONTROL BROKEN: the stand-in '$control' passed the check, so the check cannot fail" >&2
            cat "$scratch/$control.out" >&2
            exit 1
        fi
        echo "control '$control': failed as it must"
    done
    # And one that must PASS: the same three lines as a Windows build writes them, with CR LF.
    stand_in crlf "case \"\$*\" in *--vary*) t=$real_varied;; *) t=$real_total;; esac; printf 'palette checksum %s\r\ntotal checksum %s\r\n' $EXPECT_PALETTE \"\$t\""
    if ! check "$scratch/crlf" > "$scratch/crlf.out" 2>&1; then
        echo "verify-skin-bench: CONTROL BROKEN: the stand-in 'crlf' failed the check, so a Windows build's lines are not read" >&2
        cat "$scratch/crlf.out" >&2
        exit 1
    fi
    echo "control 'crlf': passed as it must"
fi

echo "skin_bench: its checksums"
if check "$exe"; then
    echo "skin_bench: all held"
else
    echo "skin_bench: a checksum is not what it must be. A change that is meant to move the palettes records the new value here, with the reason." >&2
    exit 1
fi

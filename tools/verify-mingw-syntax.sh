#!/usr/bin/env bash
#
# A MINGW SYNTAX-ONLY CHECK over the translation units that have a Windows branch.
#
#   tools/verify-mingw-syntax.sh --db <compile_commands.json>
#   tools/verify-mingw-syntax.sh --db <compile_commands.json> --selftest
#
# It runs `x86_64-w64-mingw32-g++ -fsyntax-only` (MinGW-w64; SUPERSONIC_MINGW_CXX names another) on every .cpp of src/, tests/, plugins/ and
# tools/ that has a `_WIN32` branch, on src/core/AudioMixer.cpp (the mixer the Windows audio path drives) and on the sample plugin (a DLL there),
# and on each header that has such a branch, through a one-line unit of its own.
#
# WHAT IT IS NOT. It is NOT MSVC: MSVC's front end, headers, warnings and `_MSC_VER` branches are another thing, and a file MinGW accepts can fail
# there. It does NOT LINK: a missing library, an unresolved symbol or a wrong `#pragma comment(lib)` is not seen. It RUNS NOTHING: no behaviour of
# the Windows code is checked by it. What it finds is what a compiler finds: a typo, a missing include, a type or a name that is not there.
#
# The include paths and definitions of each file are read from a configured tree's compile database (made on this machine, so for Linux): the
# platform definitions are replaced by Windows's and the vendored Vulkan headers are added. Warnings are counted and shown, and do not fail.
#
# Exit 0: every unit compiled. 1: one did not. 2: usage. 77: NOT CHECKED (no MinGW compiler, or no python3).
# --selftest is the control, and runs instead of the check: a planted syntax error in the Windows branch of a copy of UdpTransport.cpp must FAIL
# (the unbroken copy must pass, and the same error planted in its POSIX branch must pass, which is what shows the Windows branch is what is read),
# and so must a planted error in a header; and a unit with thousands of errors, or thousands of warnings, must still reach the summary with status 1 or 0.
# A gate that cannot fail is the failure this repository has shipped before.

set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

CXX="${SUPERSONIC_MINGW_CXX:-x86_64-w64-mingw32-g++}"
JOBS="${JOBS:-2}"
db=""
selftest=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --db) db="${2:?--db needs a path}"; shift 2 ;;
        --selftest) selftest=1; shift ;;
        -h|--help) echo "usage: tools/verify-mingw-syntax.sh --db <compile_commands.json> [--selftest]"; exit 0 ;;
        *) echo "verify-mingw-syntax: unknown argument: $1" >&2; exit 2 ;;
    esac
done
if ! command -v "$CXX" >/dev/null 2>&1; then
    echo "mingw: NOT CHECKED - no $CXX (a MinGW-w64 cross compiler: apt-get install g++-mingw-w64-x86-64). This is not a pass."
    exit 77
fi
if ! command -v python3 >/dev/null 2>&1; then
    echo "mingw: NOT CHECKED - no python3 to read the compile database. This is not a pass."
    exit 77
fi
[ -n "$db" ] && [ -f "$db" ] || { echo "verify-mingw-syntax: --db <compile_commands.json> is required (configure a tree with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)" >&2; exit 2; }
vulkan="$(ls -d third_party/Vulkan-Headers-*/include 2>/dev/null | head -n 1 || true)"
[ -n "$vulkan" ] || { echo "verify-mingw-syntax: no third_party/Vulkan-Headers-*/include" >&2; exit 2; }

scratch="$(mktemp -d "${TMPDIR:-/tmp}/verify-mingw-syntax.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT

# The units: every .cpp with a Windows branch, plus the two named above. The headers with a branch are read through units of their own.
units="$(grep -rl --include='*.cpp' '_WIN32' src tests plugins tools 2>/dev/null || true)"
units="$(printf '%s\n%s\n%s\n' "$units" src/core/AudioMixer.cpp plugins/sample_scripts/SampleScripts.cpp | grep -v '^$' | sort -u)"
headers="$(grep -rl --include='*.h' --include='*.hpp' '_WIN32' src tests plugins tools 2>/dev/null | sort -u || true)"

# One line per unit: its path, then each flag, tab separated. The database's platform definitions are Linux's and are replaced.
flags_of() {
    python3 -I - "$db" "$vulkan" "$PWD" "$@" <<'PY'
import json, os, shlex, sys
db, vulkan, root, units = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
entries = json.load(open(db))
def flags(command):
    args = shlex.split(command)
    out = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-isystem" and i + 1 < len(args):
            out += ["-isystem", args[i + 1]]
            i += 1
        elif a.startswith(("-D", "-I", "-isystem")) and not a.startswith(("-DSUPERSONIC_PLATFORM_", "-DSUPERSONIC_AUDIO_")):
            out.append(a)
        i += 1
    return out + ["-DSUPERSONIC_PLATFORM_WINDOWS=1", "-isystem", os.path.join(root, vulkan)]
by_file = {}
for e in entries:
    by_file.setdefault(os.path.relpath(e["file"], root), e.get("command") or " ".join(map(shlex.quote, e["arguments"])))
fallback = by_file.get(os.path.join("src", "core", "Log.cpp")) or next(iter(by_file.values()))
for unit in units:
    known = unit in by_file
    print("\t".join([unit, "db" if known else "fallback"] + flags(by_file.get(unit, fallback))))
PY
}

# compile <label> <source> <flags...>: the compiler's messages go to <scratch>/<label>.log. Returns the compiler's status.
compile() {
    local label="$1" source="$2"
    shift 2
    "$CXX" -fsyntax-only -std=c++20 -Wall -Wextra -Isrc -Itests "$@" "$source" > "$scratch/$label.log" 2>&1
}

if [ "$selftest" -eq 1 ]; then
    unit=src/core/net/UdpTransport.cpp
    IFS=$'\t' read -r -a line <<<"$(flags_of "$unit")"
    flags=("${line[@]:2}")
    # A copy of the unit beside nothing, so that its relative includes still resolve from src/.
    cp "$unit" "$scratch/unit.cpp"
    broken=0
    if ! compile good "$scratch/unit.cpp" "${flags[@]}"; then
        echo "mingw: CONTROL BROKEN: the unbroken copy of $unit does not compile:" >&2; head -n 20 "$scratch/good.log" >&2; exit 1
    fi
    echo "control held: the unbroken copy of $unit compiles"
    awk '{print} /^using Handle = SOCKET;/ && !done {print "this is not C++"; done = 1}' "$unit" > "$scratch/windows.cpp"
    awk '{print} /^using Handle = int;/ && !done {print "this is not C++"; done = 1}' "$unit" > "$scratch/posix.cpp"
    for name in windows posix; do
        cmp -s "$unit" "$scratch/$name.cpp" && { echo "mingw: CONTROL BROKEN: the $name plant changed nothing (the line it looks for is gone)" >&2; broken=1; }
    done
    if compile windows "$scratch/windows.cpp" "${flags[@]}"; then
        echo "mingw: CONTROL BROKEN: a syntax error planted in the Windows branch compiled, so the check cannot fail" >&2; broken=1
    else
        echo "control held: a syntax error planted in the Windows branch fails ($(grep -m1 -o 'error:.*' "$scratch/windows.log"))"
    fi
    if compile posix "$scratch/posix.cpp" "${flags[@]}"; then
        echo "control held: the same error planted in the POSIX branch is not read: the Windows branch is what this compiles"
    else
        echo "mingw: CONTROL BROKEN: an error in the POSIX branch failed, so _WIN32 is not defined here" >&2; broken=1
    fi
    printf '#pragma once\nthis is not C++ either\n' > "$scratch/bad.hpp"
    printf '#include "%s"\n' "$scratch/bad.hpp" > "$scratch/header.cpp"
    if compile header "$scratch/header.cpp" "${flags[@]}"; then
        echo "mingw: CONTROL BROKEN: a header with a syntax error, read through its unit, compiled" >&2; broken=1
    else
        echo "control held: a header with a syntax error fails through its unit"
    fi
    # A LONG report: thousands of errors, and then thousands of warnings and no error, must still reach the last line with status 1 and 0. A pipeline that cuts a long
    # report with `head` kills the writer with SIGPIPE, which under `set -euo pipefail` ended the check with status 141, the later units uncompiled and no summary. A copy
    # of this script runs on a small tree of its own.
    tree="$scratch/tree"
    mkdir -p "$tree/tools" "$tree/third_party/Vulkan-Headers-stub/include" "$tree/src/core" "$tree/plugins/sample_scripts"
    self="tools/$(basename "${BASH_SOURCE[0]}")"
    cp "$self" "$tree/$self"
    for file in src/core/Log.cpp src/core/AudioMixer.cpp plugins/sample_scripts/SampleScripts.cpp; do
        echo "int ${file//[^A-Za-z]/_}() { return 0; }" > "$tree/$file"
    done
    printf '[{"directory": "%s", "command": "c++ -std=c++20 -c src/core/Log.cpp", "file": "%s/src/core/Log.cpp"}]\n' "$tree" "$tree" > "$tree/db.json"
    for kind in errors warnings; do
        {
            echo '#ifdef _WIN32'
            echo 'void planted() {'
            if [ "$kind" = errors ]; then
                awk 'BEGIN { for (i = 0; i < 3000; ++i) printf "    int e%d = undeclared%d;\n", i, i }'
            else
                awk 'BEGIN { for (i = 0; i < 3000; ++i) printf "    int unused%d = %d;\n", i, i }'
            fi
            echo '}'
            echo '#endif'
        } > "$tree/src/report.cpp"
        code=0
        JOBS="$JOBS" bash "$tree/$self" --db "$tree/db.json" > "$scratch/report.out" 2>&1 || code=$?
        if [ "$kind" = errors ]; then
            expected=1
            summary='^mingw: 1 of [0-9]* unit(s) did not compile as Windows code\.'
        else
            expected=0
            summary='^mingw: syntax and semantics only\.'
        fi
        if [ "$code" -eq "$expected" ] && grep -q "$summary" "$scratch/report.out"; then
            echo "control held: a unit with thousands of $kind reaches the summary, status $code"
        else
            echo "mingw: CONTROL BROKEN: a unit with thousands of $kind ended with status $code (expected $expected) or without its summary" >&2; broken=1
        fi
    done
    [ "$broken" -eq 0 ] || exit 1
    echo "mingw: the controls hold"
    exit 0
fi

# The headers' units.
header_units=""
n=0
for header in $headers; do
    n=$((n + 1))
    printf '#include "%s"\n' "$PWD/$header" > "$scratch/header_$n.cpp"
    header_units="$header_units $scratch/header_$n.cpp=$header"
done

# Every unit, JOBS at a time.
# shellcheck disable=SC2086
flags_of $units > "$scratch/flags.tsv"
total=0
failed=0
pids=()
names=()
reap() {
    local i
    for i in "${!pids[@]}"; do
        if wait "${pids[$i]}"; then
            echo "  ok      ${names[$i]}"
        else
            echo "  FAILED  ${names[$i]}"
            # head reads the file and sed all of head's output: nothing here is cut off while it still writes (see the selftest's long report).
            head -n 30 "$scratch/${names[$i]//\//_}.log" | sed 's/^/          /'
            failed=$((failed + 1))
        fi
    done
    pids=()
    names=()
}
start() {   # start <name> <source> <flags...>
    local name="$1" source="$2"
    shift 2
    compile "${name//\//_}" "$source" "$@" &
    pids+=("$!")
    names+=("$name")
    total=$((total + 1))
    if [ "${#pids[@]}" -ge "$JOBS" ]; then reap; fi
}
while IFS=$'\t' read -r -a line; do
    unit="${line[0]}"
    [ "${line[1]}" = db ] || echo "  note    $unit is not in the compile database: compiled with SupersonicCore's flags"
    start "$unit" "$unit" "${line[@]:2}"
done < "$scratch/flags.tsv"
# A header's unit has SupersonicCore's flags.
IFS=$'\t' read -r -a core <<<"$(flags_of src/core/Log.cpp)"
for pair in $header_units; do
    start "${pair#*=}" "${pair%%=*}" "${core[@]:2}"
done
if [ "${#pids[@]}" -gt 0 ]; then reap; fi

warnings="$(cat "$scratch"/*.log 2>/dev/null | grep -c 'warning:' || true)"
if [ "$warnings" -gt 0 ]; then
    echo "  $warnings warning line(s) from MinGW (shown, not failed):"
    cat "$scratch"/*.log | grep 'warning:' | sed "s|$PWD/||" | sort -u | sed -n '1,20s/^/    /p'
fi
if [ "$failed" -ne 0 ]; then
    echo "mingw: $failed of $total unit(s) did not compile as Windows code." >&2
    exit 1
fi
echo "mingw: $total units with a Windows branch compile as Windows code with $("$CXX" -dumpfullversion 2>/dev/null || "$CXX" -dumpversion) ($CXX)."
echo "mingw: syntax and semantics only. NOT MSVC, nothing was linked and nothing was run."

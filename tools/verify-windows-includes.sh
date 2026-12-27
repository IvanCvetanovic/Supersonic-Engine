#!/usr/bin/env bash
#
# EVERY FIRST-PARTY FILE THAT INCLUDES <windows.h> SAYS NOMINMAX FIRST.
#
#   tools/verify-windows-includes.sh
#   tools/verify-windows-includes.sh --selftest
#
# The Windows SDK defines `min` and `max` as macros in C++ too, unless NOMINMAX is defined when <windows.h> is read (<winsock2.h> reads it).
# After that, `std::max(a, b)`, `glm::min` and `std::numeric_limits<T>::max()` do not compile under MSVC. Nothing on Linux says so: MinGW's
# headers define neither macro in C++ and its libstdc++ defines NOMINMAX itself, so tools/verify-mingw-syntax.sh cannot see it. This reads the
# spelling: in src/, tests/, tools/ and plugins/, each `#include <windows.h>` or `<winsock2.h>` must follow a `#define NOMINMAX` in the same file.
#
# WHAT IT DOES NOT SEE: a <windows.h> that another header brings in (vulkan.h with VK_USE_PLATFORM_WIN32_KHR is one), and nothing is compiled.
#
# Exit 0: every include follows the define. 1: one does not, or no include was found at all. 2: usage.
# --selftest is the control, and runs instead of the check: planted files that must fail and pass, each through this script.

set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

root="."
selftest=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --root) root="${2:?--root needs a directory}"; shift 2 ;;
        --selftest) selftest=1; shift ;;
        -h|--help) echo "usage: tools/verify-windows-includes.sh [--selftest]"; exit 0 ;;
        *) echo "verify-windows-includes: unknown argument: $1" >&2; exit 2 ;;
    esac
done

if [ "$selftest" -eq 1 ]; then
    self="$PWD/tools/$(basename "${BASH_SOURCE[0]}")"
    scratch="$(mktemp -d "${TMPDIR:-/tmp}/verify-windows-includes.XXXXXX")"
    trap 'rm -rf "$scratch"' EXIT
    broken=0
    # expect <status> <what> <file text>: a tree of one file, checked by a copy of this run.
    expect() {
        local want="$1" what="$2" code=0
        rm -rf "$scratch/tree"
        mkdir -p "$scratch/tree/src"
        printf '%b' "$3" > "$scratch/tree/src/unit.cpp"
        bash "$self" --root "$scratch/tree" > "$scratch/out" 2>&1 || code=$?
        if [ "$code" -eq "$want" ]; then
            echo "control held: $what"
        else
            echo "windows-includes: CONTROL BROKEN: $what ended with status $code, expected $want" >&2
            broken=1
        fi
    }
    expect 1 "windows.h with no NOMINMAX fails" '#include <windows.h>\n'
    expect 1 "winsock2.h with no NOMINMAX fails" '#ifdef _WIN32\n#include <winsock2.h>\n#endif\n'
    expect 1 "a NOMINMAX after the include fails" '#include <windows.h>\n#define NOMINMAX\n'
    expect 1 "a NOMINMAX in a comment fails" '// #define NOMINMAX\n#include <windows.h>\n'
    expect 0 "the guarded define before the include passes" '#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#include <windows.h>\n'
    expect 0 "an indented include after the define passes" '  #  define NOMINMAX\n  #  include <Windows.h>\n'
    expect 1 "a tree with no include at all fails: a check of nothing is not a pass" 'int unit() { return 0; }\n'
    [ "$broken" -eq 0 ] || exit 1
    echo "windows-includes: the controls hold"
    exit 0
fi

cd "$root"
dirs=()
for d in src tests tools plugins; do
    if [ -d "$d" ]; then dirs+=("$d"); fi
done
[ "${#dirs[@]}" -gt 0 ] || { echo "verify-windows-includes: no src, tests, tools or plugins under $root" >&2; exit 2; }
report="$(find "${dirs[@]}" -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' -o -name '*.inl' \) -print0 | xargs -0 awk '
    FNR == 1 { said = 0 }
    /^[[:space:]]*#[[:space:]]*define[[:space:]]+NOMINMAX([^A-Za-z0-9_]|$)/ { said = 1 }
    /^[[:space:]]*#[[:space:]]*include[[:space:]]*<([Ww]indows|[Ww]in[Ss]ock2)\.h>/ {
        print (said ? "ok" : "missing") "\t" FILENAME ":" FNR
    }
' | sort)"
total="$(printf '%s\n' "$report" | grep -c . || true)"
missing="$(printf '%s\n' "$report" | grep '^missing' | cut -f2 || true)"
if [ "$total" -eq 0 ]; then
    echo "windows-includes: found no include of windows.h or winsock2.h at all, so nothing was checked" >&2
    exit 1
fi
if [ -n "$missing" ]; then
    echo "windows-includes: <windows.h> (or <winsock2.h>) is included with no NOMINMAX before it in the same file, so min and max are macros under MSVC:" >&2
    printf '%s\n' "$missing" | sed 's/^/  /' >&2
    exit 1
fi
echo "windows-includes: $total includes of windows.h or winsock2.h, each after NOMINMAX"

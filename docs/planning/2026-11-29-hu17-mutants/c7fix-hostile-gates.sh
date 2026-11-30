#!/usr/bin/env bash
# The C7 fix pass's own failing-first evidence (HU17): four hostile inputs, each one a thing the C7 gates read as a pass, run against the gate AS C7 SHIPPED IT (a git revision,
# default c25bbf1) and against this checkout's gate. A gate that cannot fail is the failure this repository has shipped before, and the reviewers found four ways in which these could not.
#
#   docs/planning/2026-11-29-hu17-mutants/c7fix-hostile-gates.sh <build tree> [--old-rev <rev>]
#
#   <build tree>   a Release tree with SupersonicHeadless, GameScripts and compile_commands.json (tools/check.sh headless builds build-check/release; build-pf is the lane's)
#
#   A  two-process leg, a program that makes and removes a copy of the plugin between two polls of the folder  (finding: the poll misses it; the folder's times do not)
#   B  two-process leg, a program that never opens the plugin and exits 0 with a hash                            (finding: nothing asked whether the plugin was loaded)
#   C  link check, a STRIPPED SupersonicHeadless                                                                  (finding: nm prints "no symbols" and every name looked for is absent)
#   D  `modes`, two programs that write NO trace and exit 0                                                       (finding: two empty traces read as identical)
#
# Prints one row a demonstration: `<id> | OLD <verdict> | NEW <verdict>`, where the verdict is PASS (exit 0) or FAIL (non-zero). The gate is right when OLD says PASS and NEW says FAIL
# (the hostile input was read as a pass, and no longer is); the script exits 0 then, and 1 when a demonstration did not show that (the control for the fix is broken, or the fix is).
# A needs a file system whose directory times tick at under 50 ms (any local one); D needs xvfb-run or a display for the windowed side of `modes` (it never opens a window itself:
# the stand-ins write nothing).
set -uo pipefail
TREE=""; REV="c25bbf1"
while [ "$#" -gt 0 ]; do
    case "$1" in
        --old-rev) REV="${2:?--old-rev needs a revision}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) TREE="$1"; shift ;;
    esac
done
[ -n "$TREE" ] && [ -d "$TREE" ] || { echo "usage: $0 <build tree> [--old-rev <rev>]" >&2; exit 2; }
TREE="$(cd "$TREE" && pwd)"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$ROOT"
T="$(mktemp -d "${TMPDIR:-/tmp}/c7fix-hostile.XXXXXX")"
trap 'rm -rf "$T"' EXIT

# the gate as shipped: its tools from the revision, beside a link to this checkout's assets (the scenes resolve against the root the tool sits in)
mkdir -p "$T/old/tools"; ln -s "$ROOT/assets" "$T/old/assets"
for f in verify-headless-two-process.sh verify-headless-link.sh verify-sim-corpus.sh; do git show "$REV:tools/$f" > "$T/old/tools/$f" || { echo "no tools/$f at $REV" >&2; exit 2; }; done

status=0
row() {   # <id> <old exit> <new exit>
    local o="FAIL" n="FAIL"; [ "$2" -eq 0 ] && o="PASS"; [ "$3" -eq 0 ] && n="PASS"
    local verdict="shown"; { [ "$o" = PASS ] && [ "$n" = FAIL ]; } || { verdict="NOT SHOWN"; status=1; }
    printf '%s | OLD %s (exit %s) | NEW %s (exit %s) | %s\n' "$1" "$o" "$2" "$n" "$3" "$verdict"
}

HEADLESS="$TREE/SupersonicHeadless"; PLUGIN="$TREE/GameScripts.so"
[ -f "$HEADLESS" ] && [ -f "$PLUGIN" ] || { echo "$TREE has no SupersonicHeadless and GameScripts.so" >&2; exit 2; }

# ---- A and B: a hostile program. In the leg's folder it misbehaves; elsewhere (the controls' folders) it is the real program.
mkdir -p "$T/real" "$T/bogus"
cp "$HEADLESS" "$PLUGIN" "$T/real/"
cp "$HEADLESS" "$T/bogus/"; printf 'not a shared library\n' > "$T/bogus/GameScripts.so"
make_wrapper() {   # <name> <what it does in the leg's folder>
    mkdir -p "$T/$1"; cp "$PLUGIN" "$T/$1/"
    cat > "$T/$1/SupersonicHeadless" <<EOF
#!/bin/sh
d=\$(dirname "\$0")
case "\$d" in
  */leg|*/leg-*) $2 ;;
  *) cp "$T/real/SupersonicHeadless" "\$d/real.bin"; exec "\$d/real.bin" "\$@" ;;
esac
EOF
    chmod +x "$T/$1/SupersonicHeadless"
}
make_wrapper transient 'cp "$d/GameScripts.so" "$d/GameScripts.loaded1.so"; rm -f "$d/GameScripts.loaded1.so"; exec "'"$T"'/real/SupersonicHeadless" "$@"'
make_wrapper unloaded  'exec "'"$T"'/bogus/SupersonicHeadless" "$@"'
for demo in "A transient:the plugin is copied and removed between two polls" "B unloaded:the plugin is never opened"; do
    id="${demo%% *}"; rest="${demo#* }"; name="${rest%%:*}"
    # the old gate passes on a run of the real thing a number of times that makes the poll's miss visible: the finding saw 5 of 6; one pass is what is needed to show it
    old=1
    for attempt in 1 2 3 4 5 6; do
        bash "$T/old/tools/verify-headless-two-process.sh" --exe "$T/$name/SupersonicHeadless" --frames 300000 > "$T/old-$id.txt" 2>&1 && { old=0; break; }
    done
    bash tools/verify-headless-two-process.sh --exe "$T/$name/SupersonicHeadless" --frames 300000 > "$T/new-$id.txt" 2>&1; new=$?
    row "$id ${rest#*:}" "$old" "$new"
done

# ---- C: a stripped headless program, in a tree of links to the real one
mkdir -p "$T/stripped/tests"
for f in "$TREE"/*; do b="$(basename "$f")"; [ "$b" = tests ] || ln -sfn "$f" "$T/stripped/$b"; done
for f in "$TREE"/tests/*; do ln -sfn "$f" "$T/stripped/tests/$(basename "$f")"; done
rm -f "$T/stripped/SupersonicHeadless"; cp "$HEADLESS" "$T/stripped/SupersonicHeadless"
if command -v strip >/dev/null 2>&1 && [ "$(uname -s)" = Linux ]; then
    strip "$T/stripped/SupersonicHeadless"
    bash "$T/old/tools/verify-headless-link.sh" "$T/stripped" > "$T/old-C.txt" 2>&1; old=$?
    bash tools/verify-headless-link.sh "$T/stripped" > "$T/new-C.txt" 2>&1; new=$?
    row "C a stripped SupersonicHeadless" "$old" "$new"
else
    echo "C | NOT RUN: needs Linux and strip(1)"
fi

# ---- D: two programs that write no trace; the corpus is the one line K2
if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || command -v xvfb-run >/dev/null 2>&1; then
    grep '^K2 ' tests/trace/corpus.txt > "$T/k2.txt"
    printf '#!/bin/sh\necho "[GameRuntime] Running as a packaged game"\nexit 0\n' > "$T/standin.sh"; chmod +x "$T/standin.sh"
    cp "$T/standin.sh" "$T/host-a.sh"; cp "$T/standin.sh" "$T/host-b.sh"
    runner=(); [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || runner=(xvfb-run -a)
    # (exit 1 either way here: this corpus holds no line that records, so `modes` ends "no line of the selection records"; what the finding is about is the K2 row)
    ${runner[@]+"${runner[@]}"} bash "$T/old/tools/verify-sim-corpus.sh" modes --host "$T/host-a.sh" --headless-host "$T/host-b.sh" --corpus "$T/k2.txt" --out "$T/outold" > "$T/old-D.txt" 2>&1
    ${runner[@]+"${runner[@]}"} bash tools/verify-sim-corpus.sh modes --host "$T/host-a.sh" --headless-host "$T/host-b.sh" --corpus "$T/k2.txt" --out "$T/outnew" > "$T/new-D.txt" 2>&1
    old=1; grep -qE '^  K2 +identical +0 trace row' "$T/old-D.txt" && old=0
    new=1; grep -qE '^  K2 +identical +0 trace row' "$T/new-D.txt" && new=0
    row "D two empty traces (the K2 row: identical or not)" "$old" "$new"
else
    echo "D | NOT RUN: needs a display or xvfb-run"
fi

if [ "$status" -ne 0 ]; then echo "c7fix-hostile-gates: a demonstration did not show OLD passing and NEW failing (above)." >&2; exit 1; fi
echo "c7fix-hostile-gates: every hostile input was read as a pass by the gate as shipped and fails the gate now."

#!/usr/bin/env bash
#
# TWO HEADLESS PROCESSES BESIDE ONE PLUGIN (HU17, C7): the claim that a headless run WRITES AND DELETES NOTHING beside the script plugin.
#
#   tools/verify-headless-two-process.sh --exe <SupersonicHeadless> [--windowed-exe <SupersonicEngine>] [--frames N] [--scene S]
#
# THE CLAIM. The windowed app loads the plugin through HotReloadEngine::WatchPlugin, which COPIES it to `<stem>.loaded<serial><ext>` beside it (staged as
# `<shadow>.staged`) so that the file being rebuilt is never the one mapped, and deletes the copy at unload. The serial is unique only inside one process: two
# processes started together beside one plugin write the same two file names, and a plugin folder that is read-only cannot be loaded from at all. A headless host
# loads the plugin IN PLACE (HotReloadEngine::LoadInPlace) and never watches it, so two of them started together beside one plugin must both run, with the same
# result, and no `*.loaded*` or `*.staged` file may appear beside the plugin at ANY poll of the folder while they do.
#
# THE LEG. A scratch folder holds a copy of the program and of GameScripts; two copies of the same run (the scene, `--frames N`, default MainScene and
# 1,000,000 frames, about five seconds each on the box that measured it) are started at once from the repository root; the folder is listed every 10 ms until
# both have ended. Required: both exit 0, both printed the same `[Headless] ... hash=<16 hex> result=ok` line, the folder never held anything but the three files
# it started with (the program, the plugin and the two runs' own output, which is written elsewhere), and at least 25 polls were made while they ran (a pair of runs that
# ended before the first poll proved nothing).
#
# THE CONTROLS (each must FAIL, or the leg is reported broken):
#   (a) the POLL: a file named like the engine's copy is planted for a moment while the poller runs: it must be seen.
#   (b) the NAME: with --windowed-exe (and somewhere to open a window: a display, or xvfb-run) the windowed engine is run in a folder of its own beside the plugin and
#       its copy must be SEEN by the same poller, so that `*.loaded*` is still what WatchPlugin writes. Without a display this control is NOT RUN, and says so (the
#       name is held by tests/test_hotreload.cpp's cases in every ctest, and by control (a)'s plant, no more).
#   (c) the COMPARISON: two runs of different lengths have different hashes, and the comparison must say so; a run that exits non-zero must fail the exit check.
#
# Exit status: 0 the leg passed and every control held (or was NOT RUN, said so); 1 a failure or a BROKEN control; 2 a usage error.

set -uo pipefail

EXE=""
WINDOWED=""
FRAMES=1000000
SCENE="assets/scenes/MainScene.scene"
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --windowed-exe) WINDOWED="${2:?--windowed-exe needs a path}"; shift 2 ;;
        --frames) FRAMES="${2:?--frames needs a count}"; shift 2 ;;
        --scene) SCENE="${2:?--scene needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-headless-two-process.sh --exe <SupersonicHeadless> [--windowed-exe <SupersonicEngine>]" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
EXE_DIR="$(dirname "$EXE")"
PLUGIN=""
for candidate in "$EXE_DIR"/GameScripts.so "$EXE_DIR"/GameScripts.dll "$EXE_DIR"/GameScripts.dylib "$EXE_DIR"/../GameScripts.so; do
    [ -f "$candidate" ] && { PLUGIN="$candidate"; break; }
done
[ -n "$PLUGIN" ] || { echo "no GameScripts beside $EXE: build the plugin (cmake --build <tree> --target GameScripts)" >&2; exit 2; }
if [ -n "$WINDOWED" ]; then
    [ -f "$WINDOWED" ] || { echo "$WINDOWED is not a file" >&2; exit 2; }
    WINDOWED="$(cd "$(dirname "$WINDOWED")" && pwd)/$(basename "$WINDOWED")"
fi
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/headless-two-process.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# The folder's contents that are not the program and the plugin, as one line (nothing: empty). `.loaded` and `.staged` are what WatchPlugin writes.
stray() { ls -A "$1" 2>/dev/null | grep -E '\.loaded|\.staged' | tr '\n' ' '; }

# poll <folder> <pid file or -> <results file>: lists the folder every 10 ms until every pid named in the file has ended (or, with `-`, until <results>.stop exists).
# Writes `polls=<n> seen=<n> first=<names>`.
poll() {
    local folder="$1" pids="$2" out="$3" polls=0 seen=0 first="" names alive pid
    while :; do
        names="$(stray "$folder")"
        polls=$((polls + 1))
        if [ -n "$names" ]; then seen=$((seen + 1)); [ -n "$first" ] || first="$names"; fi
        if [ "$pids" = "-" ]; then
            [ -e "$out.stop" ] && break
        else
            alive=0
            for pid in $(cat "$pids" 2>/dev/null); do kill -0 "$pid" 2>/dev/null && alive=1; done
            [ "$alive" -eq 1 ] || break
        fi
        sleep 0.01
    done
    printf 'polls=%s seen=%s first=%s\n' "$polls" "$seen" "$first" > "$out"
}
field() { sed -n "s/.*$2=\\([^ ]*\\).*/\\1/p" "$1" | head -n 1; }

# the two things the leg requires of a pair of runs, as functions so that the controls can be run on them
hash_of() { grep -E '^\[Headless\] ' "$1" | tail -n 1 | sed -n 's/.*hash=\([0-9a-f]\{16\}\).*result=ok.*/\1/p'; }
same_hash() { local a b; a="$(hash_of "$1")"; b="$(hash_of "$2")"; [ -n "$a" ] && [ "$a" = "$b" ]; }
both_ok() { [ "$1" = "0" ] && [ "$2" = "0" ]; }

fresh_folder() {   # <name> -> a folder with a copy of the program and the plugin
    local d="$WORK/$1"
    mkdir -p "$d"; cp "$EXE" "$d/"; cp "$PLUGIN" "$d/"
    printf '%s' "$d"
}

# ---- control (a): the poller sees a file named like the engine's copy ----------------------------------------------------------------------------
echo "Control (a): the poll sees a planted copy beside the plugin."
da="$(fresh_folder ctl-a)"
( sleep 0.3; : > "$da/GameScripts.loaded7.so"; sleep 0.3; rm -f "$da/GameScripts.loaded7.so"; sleep 0.2; : > "$WORK/ctl-a.res.stop" ) &
poll "$da" - "$WORK/ctl-a.res"
wait
seen_a="$(field "$WORK/ctl-a.res" seen)"
if [ "${seen_a:-0}" -ge 1 ]; then echo "  held: the poller saw the planted file in ${seen_a} of $(field "$WORK/ctl-a.res" polls) polls"
else broken "(a) the poller did not see a planted GameScripts.loaded7.so ($(cat "$WORK/ctl-a.res"))"; fi
if [ -n "$(stray "$da")" ]; then broken "(a) the planted file was not removed"; fi

# ---- control (c): the comparison can fail ---------------------------------------------------------------------------------------------------------
echo "Control (c): two runs of different lengths have different hashes, and a non-zero exit fails the exit check."
dc="$(fresh_folder ctl-c)"
"$dc/$(basename "$EXE")" --scene "$SCENE" --frames 100 > "$WORK/ctl-c1.out" 2>&1; code_c1=$?
"$dc/$(basename "$EXE")" --scene "$SCENE" --frames 101 > "$WORK/ctl-c2.out" 2>&1; code_c2=$?
"$dc/$(basename "$EXE")" --scene "$SCENE" --frames 100 > "$WORK/ctl-c3.out" 2>&1
"$dc/$(basename "$EXE")" --bogus-option > "$WORK/ctl-c4.out" 2>&1; code_c4=$?
if same_hash "$WORK/ctl-c1.out" "$WORK/ctl-c2.out"; then broken "(c) 100 frames and 101 frames have the same hash: $(hash_of "$WORK/ctl-c1.out")"
elif ! same_hash "$WORK/ctl-c1.out" "$WORK/ctl-c3.out"; then broken "(c) the same 100 frames twice differ: $(hash_of "$WORK/ctl-c1.out") against $(hash_of "$WORK/ctl-c3.out")"
else echo "  held: 100 frames and 101 frames differ ($(hash_of "$WORK/ctl-c1.out") against $(hash_of "$WORK/ctl-c2.out")), the same 100 frames twice do not"; fi
if both_ok "$code_c1" "$code_c4"; then broken "(c) an exit status of $code_c4 passed the exit check"; else echo "  held: an exit status of $code_c4 (a refused line) fails the exit check"; fi
if ! both_ok "$code_c1" "$code_c2"; then broken "(c) two good runs failed the exit check"; fi
if same_hash "$WORK/ctl-c4.out" "$WORK/ctl-c4.out"; then broken "(c) two runs with no result line have 'the same hash'"; else echo "  held: a run with no result line has no hash, so two of them are not the same"; fi

# ---- control (b): the windowed engine's copy is seen by the same poller ------------------------------------------------------------------------------
echo "Control (b): the windowed engine's own copy of the plugin is seen by the poller."
if [ -z "$WINDOWED" ]; then
    echo "  NOT RUN: no --windowed-exe. The name '*.loaded*' is held by test_hotreload's cases and by control (a)'s plant only."
else
    runner=()
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        if command -v xvfb-run >/dev/null 2>&1; then runner=(xvfb-run -a); else runner=(); WINDOWED=""; fi
    fi
    if [ -z "$WINDOWED" ]; then
        echo "  NOT RUN: there is nowhere to open a window (no DISPLAY and no xvfb-run). The name '*.loaded*' is held by test_hotreload's cases and by control (a)'s plant only."
    else
        db="$WORK/ctl-b"; mkdir -p "$db"; cp "$WINDOWED" "$db/"; cp "$PLUGIN" "$db/"
        : > "$WORK/ctl-b.pids"
        ( "${runner[@]}" "$db/$(basename "$WINDOWED")" --hidden --window 320x180 --fixed-step --frames 60 --scene "$SCENE" > "$WORK/ctl-b.out" 2>&1 ) &
        echo $! > "$WORK/ctl-b.pids"
        poll "$db" "$WORK/ctl-b.pids" "$WORK/ctl-b.res"
        wait
        seen_b="$(field "$WORK/ctl-b.res" seen)"
        if [ "${seen_b:-0}" -ge 1 ]; then echo "  held: the windowed engine's copy was seen in ${seen_b} of $(field "$WORK/ctl-b.res" polls) polls ($(sed -n 's/.*first=//p' "$WORK/ctl-b.res"))"
        else broken "(b) the windowed engine ran 60 frames beside the plugin and its copy was never seen ($(cat "$WORK/ctl-b.res")): '*.loaded*' is not what WatchPlugin writes any more, or the poller is blind"; fi
    fi
fi

if [ "$BROKEN" -ne 0 ]; then echo "two-process leg: CONTROL BROKEN (above): nothing below it proves anything." >&2; exit 1; fi

# ---- the leg ----------------------------------------------------------------------------------------------------------------------------------------------------
echo "The leg: two runs of $SCENE ($FRAMES frames each) started together beside one plugin."
dl="$(fresh_folder leg)"
base="$(basename "$EXE")"
before="$(ls -A "$dl" | tr '\n' ' ')"
"$dl/$base" --scene "$SCENE" --frames "$FRAMES" > "$WORK/leg-1.out" 2>&1 &
p1=$!
"$dl/$base" --scene "$SCENE" --frames "$FRAMES" > "$WORK/leg-2.out" 2>&1 &
p2=$!
printf '%s %s\n' "$p1" "$p2" > "$WORK/leg.pids"
poll "$dl" "$WORK/leg.pids" "$WORK/leg.res"
wait "$p1"; code1=$?
wait "$p2"; code2=$?
polls="$(field "$WORK/leg.res" polls)"; seen="$(field "$WORK/leg.res" seen)"
after="$(ls -A "$dl" | tr '\n' ' ')"
echo "  exit statuses $code1 and $code2; $(hash_of "$WORK/leg-1.out" | sed 's/^$/no hash/') and $(hash_of "$WORK/leg-2.out" | sed 's/^$/no hash/'); $polls polls of the folder, a stray file in $seen of them"
both_ok "$code1" "$code2" || { fail "a run did not exit 0 (statuses $code1 and $code2)"; tail -n 3 "$WORK/leg-1.out" "$WORK/leg-2.out" >&2; }
same_hash "$WORK/leg-1.out" "$WORK/leg-2.out" || fail "the two runs did not print the same hash with result=ok ($(grep -h '^\[Headless\]' "$WORK/leg-1.out" "$WORK/leg-2.out" | tr '\n' '|'))"
[ "${seen:-1}" -eq 0 ] || fail "a *.loaded* or *.staged file appeared beside the plugin in $seen polls (the first: $(sed -n 's/.*first=//p' "$WORK/leg.res")): a headless run must write nothing there"
[ "${polls:-0}" -ge 25 ] || fail "only ${polls:-0} polls were made while the runs ran: they ended too soon to show anything (raise --frames)"
[ "$before" = "$after" ] || fail "the folder held [$before] before and holds [$after] after"

if [ "$FAILED" -ne 0 ]; then echo "two-process leg: FAILED (above)." >&2; exit 1; fi
echo "two-process leg: passed (both exit 0 with one hash, $polls polls, nothing written beside the plugin), and every control that could run held."

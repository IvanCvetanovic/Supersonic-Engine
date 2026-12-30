#!/usr/bin/env bash
#
# TWO HEADLESS PROCESSES BESIDE ONE PLUGIN (HU17, C7): the claim that a headless run WRITES AND DELETES NOTHING beside the script plugin.
#
#   tools/verify-headless-two-process.sh --exe <SupersonicHeadless> [--windowed-exe <SupersonicEngine>] [--frames N] [--scene S]
#
# THE CLAIM. The windowed app loads the plugin through HotReloadEngine::WatchPlugin, which COPIES it to `<stem>.loaded<pid>-<serial><ext>` beside it (staged as
# `<shadow>.staged`) so that the file being rebuilt is never the one mapped, deletes the copy at unload and sweeps the copies dead processes left. It writes into
# the plugin's folder wherever a file can be made there, and loads the plugin in place only where none can (S30 put the pid in the name, so two processes no longer collide). A headless host
# loads the plugin IN PLACE (HotReloadEngine::LoadInPlace) and never watches it, so two of them started together beside one plugin must both run, with the same
# result, and no `*.loaded*` or `*.staged` file may appear beside the plugin at ANY poll of the folder while they do.
#
# THE LEG. A scratch folder holds a copy of the program and of GameScripts; two copies of the same run (the scene, `--frames N`, default MainScene and
# 1,000,000 frames, about five seconds each on the box that measured it) are started at once from the repository root; the folder is listed every 10 ms until
# both have ended. Required: both exit 0, BOTH LOADED THE PLUGIN (`[HotReload] loaded GameScripts... with N script(s)`: a host that logs "failed to load" and goes on, as it
# does because MainScene needs no plugin script, exits 0 with one hash and writes nothing beside a plugin it never opened), both printed the same
# `[Headless] ... hash=<16 hex> result=ok` line, the folder never held anything but the files it started with (the program, the plugin and the two runs' own output, which
# is written elsewhere) at any poll, AND THE FOLDER'S OWN MODIFICATION AND CHANGE TIMES (to the nanosecond, `stat`) are what they were before the runs started: a copy made
# and removed between two polls of 10 ms (a copy, a dlopen and an unlink, which is the usual way to harden a shadow copy) is seen by no poll and leaves the folder's
# times moved. At least 25 polls must have been made while the runs ran (a pair of runs that ended before the first poll proved nothing): a faster machine that finishes
# sooner is given four times the frames, up to three times, and only then is it a failure.
#
# EVERY program the script starts is run under timeout(1) where there is one (SUPERSONIC_TWO_PROCESS_LIMIT seconds, default 600; macOS has none, `gtimeout` of coreutils
# is used if it is there, and the script says when neither is): a host that hangs fails the leg with status 124, and does not hang the step.
#
# THE CONTROLS (each must FAIL, or the leg is reported broken):
#   (a) the POLL: a file named like the engine's copy is planted for a moment while the poller runs: it must be seen.
#   (b) the NAME: with --windowed-exe (and somewhere to open a window: a display, or xvfb-run) the windowed engine is run in a folder of its own beside the plugin and
#       its copy must be SEEN by the same poller, so that `*.loaded*` is still what WatchPlugin writes. Without a display this control is NOT CHECKED, and says so (the
#       name is held by tests/test_hotreload.cpp's cases in every ctest, and by control (a)'s plant, no more).
#   (a2) the STAMP: a file made and removed at once, which no poll can be relied on to see, must still move the folder's times.
#   (c) the COMPARISON: two runs of different lengths have different hashes, and the comparison must say so; a run that exits non-zero must fail the exit check.
#   (d) the PLUGIN: a plugin that cannot be loaded (a text file named GameScripts.so) still gives a run that exits 0 with a hash; only the `loaded` check tells the two
#       apart, and it must.
#
# Control (b) needs somewhere to open a window. Without one it is NOT CHECKED and says so, and with SUPERSONIC_REQUIRE_DISPLAY=1 (the project's rule for a gate that could not
# run) that is a FAILURE, as it is for every other windowed leg of tools/check.sh.
#
# Exit status: 0 the leg passed and every control held (or was NOT CHECKED without SUPERSONIC_REQUIRE_DISPLAY=1, said so); 1 a failure or a BROKEN control; 2 a usage error.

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

# A limit on every program started here. `timeout` is GNU coreutils (macOS has none; Homebrew's coreutils call it gtimeout). Under bash earlier than 4.4 (macOS /bin/bash is 3.2)
# an EMPTY array expanded as "${a[@]}" is an unbound variable under `set -u`, so every array that may be empty is expanded as ${a[@]+"${a[@]}"}.
LIMIT="${SUPERSONIC_TWO_PROCESS_LIMIT:-600}"
STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout "$LIMIT")
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout "$LIMIT")
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

# The folder's modification and change times, to the fraction of a second the file system keeps (GNU stat, then BSD/macOS stat), or nothing where stat cannot say.
folder_stamp() {
    local out
    if out="$(stat -c '%y %z' "$1" 2>/dev/null)" && [ -n "$out" ]; then printf '%s' "$out"; return 0; fi
    if out="$(stat -f '%Fm %Fc' "$1" 2>/dev/null)" && [ -n "$out" ]; then printf '%s' "$out"; return 0; fi
    return 1
}
# A run's own account that the plugin was opened. LoadInPlace logs `[HotReload] loaded GameScripts.so with N script(s) (reload #1).` and, where it cannot, `failed to load`.
plugin_loaded() { grep -qE '^\[HotReload\] loaded GameScripts[^ ]* with [0-9]+ script\(s\)' "$1" 2>/dev/null; }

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

# ---- control (a2): the folder's times see a file the poller can miss ------------------------------------------------------------------------------
echo "Control (a2): a file made and removed at once moves the folder's times, and reading the folder does not."
if ! folder_stamp "$da" > /dev/null; then
    fail "NOT CHECKED (a2): this platform's stat prints no modification and change time of a folder to the fraction of a second (tried: stat -c '%y %z', stat -f '%Fm %Fc'), so a file made and removed between two polls cannot be seen here"
else
    sleep 0.05   # file times tick at the kernel's clock (a few ms): leave one between the copy that made the folder and the plant
    st0="$(folder_stamp "$da")"
    ls -A "$da" > /dev/null; stray "$da" > /dev/null
    st_quiet="$(folder_stamp "$da")"
    sleep 0.05
    : > "$da/GameScripts.loaded8.so"; rm -f "$da/GameScripts.loaded8.so"
    st1="$(folder_stamp "$da")"
    if [ "$st0" != "$st_quiet" ]; then broken "(a2) listing the folder moved its times ($st0 then $st_quiet): the leg would fail on its own poller"
    elif [ "$st0" = "$st1" ]; then broken "(a2) a file made and removed at once did not move the folder's times ($st0): the stamp is blind to what the poller can miss"
    else echo "  held: listing the folder leaves its times alone; a file made and removed at once moves them ($st0 to $st1)"; fi
fi

# ---- control (c): the comparison can fail ---------------------------------------------------------------------------------------------------------
echo "Control (c): two runs of different lengths have different hashes, and a non-zero exit fails the exit check."
dc="$(fresh_folder ctl-c)"
${STOPPER[@]+"${STOPPER[@]}"} "$dc/$(basename "$EXE")" --scene "$SCENE" --frames 100 > "$WORK/ctl-c1.out" 2>&1; code_c1=$?
${STOPPER[@]+"${STOPPER[@]}"} "$dc/$(basename "$EXE")" --scene "$SCENE" --frames 101 > "$WORK/ctl-c2.out" 2>&1; code_c2=$?
${STOPPER[@]+"${STOPPER[@]}"} "$dc/$(basename "$EXE")" --scene "$SCENE" --frames 100 > "$WORK/ctl-c3.out" 2>&1
${STOPPER[@]+"${STOPPER[@]}"} "$dc/$(basename "$EXE")" --bogus-option > "$WORK/ctl-c4.out" 2>&1; code_c4=$?
for n in 1 2 3; do plugin_loaded "$WORK/ctl-c$n.out" || broken "(c) a control run (ctl-c$n) did not load the plugin ($(grep -h '\[HotReload\]' "$WORK/ctl-c$n.out" | head -n 1)): nothing it shows is about the plugin"; done
if same_hash "$WORK/ctl-c1.out" "$WORK/ctl-c2.out"; then broken "(c) 100 frames and 101 frames have the same hash: $(hash_of "$WORK/ctl-c1.out")"
elif ! same_hash "$WORK/ctl-c1.out" "$WORK/ctl-c3.out"; then broken "(c) the same 100 frames twice differ: $(hash_of "$WORK/ctl-c1.out") against $(hash_of "$WORK/ctl-c3.out")"
else echo "  held: 100 frames and 101 frames differ ($(hash_of "$WORK/ctl-c1.out") against $(hash_of "$WORK/ctl-c2.out")), the same 100 frames twice do not"; fi
if both_ok "$code_c1" "$code_c4"; then broken "(c) an exit status of $code_c4 passed the exit check"; else echo "  held: an exit status of $code_c4 (a refused line) fails the exit check"; fi
if ! both_ok "$code_c1" "$code_c2"; then broken "(c) two good runs failed the exit check"; fi
if same_hash "$WORK/ctl-c4.out" "$WORK/ctl-c4.out"; then broken "(c) two runs with no result line have 'the same hash'"; else echo "  held: a run with no result line has no hash, so two of them are not the same"; fi

# ---- control (d): a plugin that did not load is told apart from one that did ------------------------------------------------------------------------------
echo "Control (d): a run beside a plugin that cannot be loaded exits 0 with a hash, and the loaded check says it did not load."
dd="$WORK/ctl-d"; mkdir -p "$dd"; cp "$EXE" "$dd/"; printf 'not a shared library\n' > "$dd/$(basename "$PLUGIN")"
${STOPPER[@]+"${STOPPER[@]}"} "$dd/$(basename "$EXE")" --scene "$SCENE" --frames 100 > "$WORK/ctl-d.out" 2>&1; code_d=$?
if [ "$code_d" -ne 0 ] || [ -z "$(hash_of "$WORK/ctl-d.out")" ]; then broken "(d) a run beside an unloadable plugin was expected to exit 0 with a hash (it is the case the check exists for) and exited $code_d: $(tail -n 2 "$WORK/ctl-d.out" | tr '\n' '|')"
elif plugin_loaded "$WORK/ctl-d.out"; then broken "(d) a run beside a text file named GameScripts claims to have loaded the plugin"
else echo "  held: exit 0, hash $(hash_of "$WORK/ctl-d.out"), and no 'loaded GameScripts' line ($(grep -h '\[HotReload\]' "$WORK/ctl-d.out" | head -n 1 | cut -c1-90))"; fi

# ---- control (b): the windowed engine's copy is seen by the same poller ------------------------------------------------------------------------------
echo "Control (b): the windowed engine's own copy of the plugin is seen by the poller."
b_unrunnable=""
runner=()
if [ -z "$WINDOWED" ]; then
    b_unrunnable="no --windowed-exe was given"
elif [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then runner=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset"); else b_unrunnable="there is nowhere to open a window (no DISPLAY and no xvfb-run)"; fi
fi
if [ -n "$b_unrunnable" ]; then
    echo "  NOT CHECKED: $b_unrunnable. The name '*.loaded*' is held by test_hotreload's cases and by control (a)'s plant only."
    if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then fail "NOT CHECKED (b): $b_unrunnable, and SUPERSONIC_REQUIRE_DISPLAY=1 makes a control that could not run a failure, not a skip"; fi
else
    db="$WORK/ctl-b"; mkdir -p "$db"; cp "$WINDOWED" "$db/"; cp "$PLUGIN" "$db/"
    : > "$WORK/ctl-b.pids"
    ( ${runner[@]+"${runner[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$db/$(basename "$WINDOWED")" --hidden --window 320x180 --fixed-step --frames 60 --scene "$SCENE" > "$WORK/ctl-b.out" 2>&1 ) &
    echo $! > "$WORK/ctl-b.pids"
    poll "$db" "$WORK/ctl-b.pids" "$WORK/ctl-b.res"
    wait
    seen_b="$(field "$WORK/ctl-b.res" seen)"
    if [ "${seen_b:-0}" -ge 1 ]; then echo "  held: the windowed engine's copy was seen in ${seen_b} of $(field "$WORK/ctl-b.res" polls) polls ($(sed -n 's/.*first=//p' "$WORK/ctl-b.res"))"
    else broken "(b) the windowed engine ran 60 frames beside the plugin and its copy was never seen ($(cat "$WORK/ctl-b.res")): '*.loaded*' is not what WatchPlugin writes any more, or the poller is blind"; fi
fi

if [ "$BROKEN" -ne 0 ]; then echo "two-process leg: CONTROL BROKEN (above): nothing below it proves anything." >&2; exit 1; fi

# ---- the leg ----------------------------------------------------------------------------------------------------------------------------------------------------
# run_leg <frames>: two runs started together beside one plugin, the folder polled and stamped. Sets LEG_* and leaves a failure in FAILED only for what is wrong whatever the length.
run_leg() {
    local frames="$1" dl base before after stamp_before stamp_after p1 p2 code1 code2 n seen
    echo "The leg: two runs of $SCENE ($frames frames each) started together beside one plugin."
    dl="$(fresh_folder "leg-$frames")"
    base="$(basename "$EXE")"
    before="$(ls -A "$dl" | tr '\n' ' ')"
    sleep 0.05   # one tick of the file system's clock between the copy that made the folder and the runs
    stamp_before="$(folder_stamp "$dl")"
    ${STOPPER[@]+"${STOPPER[@]}"} "$dl/$base" --scene "$SCENE" --frames "$frames" > "$WORK/leg-1.out" 2>&1 &
    p1=$!
    ${STOPPER[@]+"${STOPPER[@]}"} "$dl/$base" --scene "$SCENE" --frames "$frames" > "$WORK/leg-2.out" 2>&1 &
    p2=$!
    printf '%s %s\n' "$p1" "$p2" > "$WORK/leg.pids"
    poll "$dl" "$WORK/leg.pids" "$WORK/leg.res"
    wait "$p1"; code1=$?
    wait "$p2"; code2=$?
    LEG_POLLS="$(field "$WORK/leg.res" polls)"; seen="$(field "$WORK/leg.res" seen)"
    after="$(ls -A "$dl" | tr '\n' ' ')"
    stamp_after="$(folder_stamp "$dl")"
    echo "  exit statuses $code1 and $code2; $(hash_of "$WORK/leg-1.out" | sed 's/^$/no hash/') and $(hash_of "$WORK/leg-2.out" | sed 's/^$/no hash/'); $LEG_POLLS polls of the folder, a stray file in $seen of them"
    both_ok "$code1" "$code2" || { fail "a run did not exit 0 (statuses $code1 and $code2; 124 is the limit of ${LIMIT}s)"; tail -n 3 "$WORK/leg-1.out" "$WORK/leg-2.out" >&2; }
    for n in 1 2; do
        plugin_loaded "$WORK/leg-$n.out" || fail "run $n did not load the plugin ($(grep -h '\[HotReload\]' "$WORK/leg-$n.out" | head -n 1 | cut -c1-160)): a run that never opened it writes nothing beside it, and shows nothing"
    done
    same_hash "$WORK/leg-1.out" "$WORK/leg-2.out" || fail "the two runs did not print the same hash with result=ok ($(grep -h '^\[Headless\]' "$WORK/leg-1.out" "$WORK/leg-2.out" | tr '\n' '|'))"
    [ "${seen:-1}" -eq 0 ] || fail "a *.loaded* or *.staged file appeared beside the plugin in $seen polls (the first: $(sed -n 's/.*first=//p' "$WORK/leg.res")): a headless run must write nothing there"
    [ "$before" = "$after" ] || fail "the folder held [$before] before and holds [$after] after"
    [ "$stamp_before" = "$stamp_after" ] || fail "the folder's modification and change times moved while the runs ran ($stamp_before, then $stamp_after): something was made or removed in it, which no poll saw"
}

frames="$FRAMES"; attempt=1
while :; do
    run_leg "$frames"
    [ "${LEG_POLLS:-0}" -ge 25 ] && break
    if [ "$attempt" -ge 4 ]; then fail "only ${LEG_POLLS:-0} polls were made while the runs ran, with $frames frames each: they ended too soon to show anything"; break; fi
    attempt=$((attempt + 1)); frames=$((frames * 4))
    echo "  only ${LEG_POLLS:-0} polls (25 needed): the runs ended too soon to show anything; again with $frames frames."
done

if [ "$FAILED" -ne 0 ]; then echo "two-process leg: FAILED (above)." >&2; exit 1; fi
echo "two-process leg: passed (both exit 0 with one hash and the plugin loaded, $LEG_POLLS polls, nothing written beside the plugin, the folder's times unmoved), and every control that could run held$( [ -n "$b_unrunnable" ] && echo "; control (b) NOT CHECKED, said above" )."

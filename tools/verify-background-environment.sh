#!/usr/bin/env bash
#
# Holds S21 A2's one line of the app (`SetEnvironmentLoading(Background, cache)` in SupersonicApp's constructor, for a run a person watches): no suite can construct the
# app, and every other gate runs it with --hidden or --frames, which load an environment on the frame that asks, so deleting the line passed all of them.
# The rule itself (LaunchOptions::loadsEnvironmentsInBackground) is test_launchoptions', and the renderer's background path is test_device's.
#
#   tools/verify-background-environment.sh --exe build-check/release/SupersonicEngine
#
# Every run is the editor on tests/fixtures/ibl_flat.scene, which names tests/fixtures/env_flat.hdr, in a scratch project folder (links to assets and tests, so the
# checkout's imgui.ini and logs are not touched) with a user data folder of its own (SUPERSONIC_USER_DATA), where only a background load ever keeps what it baked.
#
#   (1) `--hidden --frames 12 --fixed-step`: the control run. Exit 0, the HDRI is loaded, and NOTHING is written to the cache.
#   (2) a watched run (no --hidden, no --frames): a `.ibl` file appears in the cache and the log says the HDRI was loaded (not from the cache).
#   (3) a second watched run: the log says it was read "from the cache.".
#   A watched run has no end of its own, so the script stops the engine it started, by its process id, once what it waits for has happened, 30 s after the HDRI was
#   loaded without it, or after SUPERSONIC_BACKGROUND_WAIT seconds (default 180).
#   Controls that must fail: stand-ins that write a cache file whatever they are given (1), that load and keep nothing (2), that keep a file and never say they
#   loaded (2), and that never read from the cache (3).
#
# Needs a window (a display, or xvfb-run: it wraps the engine in xvfb-run when there is none); with neither it says NOT CHECKED and exits 77.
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
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-background-environment.sh --exe <SupersonicEngine>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."
ROOT="$(pwd)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/background-env.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

WAIT="${SUPERSONIC_BACKGROUND_WAIT:-180}"
HDRI="Loaded tests/fixtures/env_flat.hdr"

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout "$((WAIT + 60))")
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout "$((WAIT + 60))")
else echo "note: no timeout(1) or gtimeout here: a program that hangs at its start would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else echo "NOT CHECKED - no DISPLAY and no xvfb-run: the background loading of environments was not run against the engine. This is not a pass."; exit 77; fi
fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# A fresh project folder per case. The user data folder is the one the cache goes to; it is emptied only when a case asks.
PROJECT="$WORK/project"
USERDATA="$WORK/userdata"
fresh_project() {
    rm -rf "$PROJECT"; mkdir -p "$PROJECT"
    local name
    for name in assets tests; do [ -e "$ROOT/$name" ] && ln -s "$ROOT/$name" "$PROJECT/$name"; done
}
cache_files() { find "$USERDATA" -type f -name '*.ibl' 2>/dev/null | wc -l | tr -d ' '; }

# run_watched <program> <log> <what: file | cached>: a run with no end of its own, stopped by its process id when what it waits for has happened.
run_watched() {
    local program="$1" log="$2" what="$3"
    local pidfile="$WORK/pid"
    fresh_project
    rm -f "$pidfile"
    : > "$log"
    (cd "$PROJECT" && SUPERSONIC_USER_DATA="$USERDATA" ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} \
        bash -c 'echo "$$" > "$1"; shift; exec "$@"' _ "$pidfile" "$program" --window 320x180 --scene tests/fixtures/ibl_flat.scene) > "$log" 2>&1 &
    local job=$! pid="" started="$SECONDS" loaded=""
    while kill -0 "$job" 2>/dev/null; do
        [ -z "$pid" ] && [ -s "$pidfile" ] && pid="$(cat "$pidfile")"
        if [ "$what" = "file" ]; then [ "$(cache_files)" != "0" ] && break
        else grep -qF ', from the cache.' "$log" && break; fi
        [ -z "$loaded" ] && grep -qF -- "$HDRI" "$log" && loaded="$SECONDS"
        [ -n "$loaded" ] && [ $((SECONDS - loaded)) -ge 30 ] && break
        [ $((SECONDS - started)) -ge "$WAIT" ] && break
        sleep 0.2
    done
    [ -z "$pid" ] && [ -s "$pidfile" ] && pid="$(cat "$pidfile")"
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
        kill "$pid" 2>/dev/null
        local i
        for i in $(seq 50); do kill -0 "$pid" 2>/dev/null || break; sleep 0.2; done
        kill -0 "$pid" 2>/dev/null && kill -9 "$pid" 2>/dev/null
    fi
    wait "$job" 2>/dev/null
}

# verdict_control <program> <log>: prints what is wrong, nothing when it is right.
verdict_control() {
    local program="$1" log="$2" bad="" code=0
    rm -rf "$USERDATA"
    fresh_project
    (cd "$PROJECT" && SUPERSONIC_USER_DATA="$USERDATA" ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --frames 12 --fixed-step \
        --window 320x180 --scene tests/fixtures/ibl_flat.scene) > "$log" 2>&1
    code=$?
    [ "$code" = "0" ] || bad="$bad exit status $code (wanted 0);"
    grep -qF -- "$HDRI" "$log" || bad="$bad the HDRI was not loaded;"
    [ "$(cache_files)" = "0" ] || bad="$bad a reproducible run wrote the cache;"
    printf '%s' "$bad"
}

# verdict_cold <program> <log>: a watched run from an empty cache keeps what it baked.
verdict_cold() {
    local program="$1" log="$2" bad=""
    rm -rf "$USERDATA"
    run_watched "$program" "$log" file
    grep -qF -- "$HDRI" "$log" || bad="$bad the HDRI was not loaded;"
    ! grep -qF ', from the cache.' "$log" || bad="$bad an empty cache answered;"
    [ "$(cache_files)" != "0" ] || bad="$bad no .ibl file was kept: the app did not load in the background;"
    printf '%s' "$bad"
}

# verdict_warm <program> <log>: and the next watched run reads it (the cache as verdict_cold left it).
verdict_warm() {
    local program="$1" log="$2" bad=""
    run_watched "$program" "$log" cached
    grep -qF ', from the cache.' "$log" || bad="$bad the second run did not read the cache;"
    printf '%s' "$bad"
}

# Stand-ins for the controls: each says and keeps what its name says, and ends on its own.
stand_in() {   # stand_in <name> <keep a file: 1|0> <say: a line or nothing>
    local file="$WORK/$1"
    {
        echo '#!/usr/bin/env bash'
        [ "$2" = "1" ] && echo 'mkdir -p "$SUPERSONIC_USER_DATA/x/cache/ibl" && echo bytes > "$SUPERSONIC_USER_DATA/x/cache/ibl/0000000000000001.ibl"'
        [ -n "$3" ] && echo "echo '$3'"
        echo 'exit 0'
    } > "$file"
    chmod +x "$file"
}
stand_in writes-always 1 "$HDRI (8x4) into a 32 cube with 5 roughness levels."
stand_in keeps-nothing 0 "$HDRI (8x4) into a 32 cube with 5 roughness levels."
stand_in says-nothing 1 ""
stand_in good 1 "$HDRI (8x4) into a 32 cube with 5 roughness levels."
stand_in cached 1 "$HDRI (8x4) into a 32 cube with 5 roughness levels, from the cache."

# The controls first: each stand-in must be refused by the check it is aimed at, and the good ones accepted.
[ -n "$(verdict_control "$WORK/writes-always" "$WORK/c1.txt")" ] || broken "a program that writes the cache whatever it is given passed (1)"
[ -n "$(verdict_cold "$WORK/keeps-nothing" "$WORK/c2.txt")" ] || broken "a program that loads and keeps nothing passed (2)"
[ -n "$(verdict_cold "$WORK/says-nothing" "$WORK/c3.txt")" ] || broken "a program that keeps a file and never says it loaded passed (2)"
[ -z "$(verdict_cold "$WORK/good" "$WORK/c4.txt")" ] || broken "a stand-in that loads and keeps was refused by (2)"
[ -n "$(verdict_warm "$WORK/good" "$WORK/c5.txt")" ] || broken "a program that never reads from the cache passed (3)"
[ -z "$(verdict_warm "$WORK/cached" "$WORK/c6.txt")" ] || broken "a stand-in that reads from the cache was refused by (3)"
if [ "$BROKEN" != "0" ]; then echo "verify-background-environment: a control is broken (above)"; exit 1; fi

bad="$(verdict_control "$EXE" "$WORK/control.txt")"
[ -z "$bad" ] && echo "ok   --hidden --frames: the HDRI loaded, and nothing kept" || { fail "a reproducible run:$bad"; tail -n 20 "$WORK/control.txt" >&2; }
bad="$(verdict_cold "$EXE" "$WORK/cold.txt")"
[ -z "$bad" ] && echo "ok   a watched run keeps what it baked" || { fail "the first watched run:$bad"; tail -n 20 "$WORK/cold.txt" >&2; }
bad="$(verdict_warm "$EXE" "$WORK/warm.txt")"
[ -z "$bad" ] && echo "ok   the next watched run reads it from the cache" || { fail "the second watched run:$bad"; tail -n 20 "$WORK/warm.txt" >&2; }

[ "$FAILED" = "0" ] || { echo "verify-background-environment: FAILED"; exit 1; }
echo "verify-background-environment: held"

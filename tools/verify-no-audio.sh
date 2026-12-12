#!/usr/bin/env bash
#
# Proves `--no-audio` reaches the engine (S10): the one line of the app that turns the flag into an AudioEngine with no device
# (`audioOptions.headless = options.noAudio;` in SupersonicApp's constructor) is read by no suite, because no suite can construct the app.
# The launch parser's half (`--no-audio` is read, takes no value, is in the usage text) is held by test_launchoptions.
#
#   tools/verify-no-audio.sh --exe build-check/release/SupersonicEngine
#
#   (1) `--hidden --frames 5 --fixed-step --window 320x180 --no-audio`: exit 0 and the engine says "[AudioEngine] headless (no device)."
#   (2) the same without the flag: exit 0 and it does NOT say so (it says what the platform's backend made of the machine: a device, or none).
#   Controls that must fail: a stand-in that prints (1)'s line and exits 1 fails (1) on the status; one that prints nothing and exits 0 fails (1) on the line;
#   and one that prints the headless line whatever it is given fails (2).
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
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-no-audio.sh --exe <SupersonicEngine>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/no-audio.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 120)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 120)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a)
    else echo "NOT CHECKED - no DISPLAY and no xvfb-run: --no-audio was not run against the engine. This is not a pass."; exit 77; fi
fi

LINE="[AudioEngine] headless (no device)."
FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

RUN_CODE=0
# run <program> <out file> <extra args...>
run() {
    local program="$1" out="$2"; shift 2
    ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --frames 5 --fixed-step --window 320x180 "$@" > "$out" 2>&1
    RUN_CODE=$?
}
# said <out file> <0: must hold the line | 1: must not>: prints what is wrong, nothing when it is right
verdict() {
    local program="$1" out="$2" want="$3" flag="$4" bad=""
    run "$program" "$out" $flag
    [ "$RUN_CODE" = "0" ] || bad="$bad exit status $RUN_CODE (wanted 0);"
    if grep -qF -- "$LINE" "$out"; then [ "$want" = "line" ] || bad="$bad the headless line is there and should not be;"
    else [ "$want" = "line" ] && bad="$bad no \"$LINE\";"; fi
    printf '%s' "$bad"
}

# Stand-ins for the controls: a program is a script that prints, so the same `run` reads it.
printf '#!/usr/bin/env bash\necho "%s"\nexit 1\n' "$LINE" > "$WORK/says-and-fails"
printf '#!/usr/bin/env bash\nexit 0\n' > "$WORK/says-nothing"
printf '#!/usr/bin/env bash\necho "%s"\nexit 0\n' "$LINE" > "$WORK/always-headless"
chmod +x "$WORK/says-and-fails" "$WORK/says-nothing" "$WORK/always-headless"

# The controls first: each stand-in must be refused by the check it is aimed at.
[ -n "$(verdict "$WORK/says-and-fails" "$WORK/c1.txt" line --no-audio)" ] || broken "a program that says the line and exits 1 passed (1)"
[ -n "$(verdict "$WORK/says-nothing" "$WORK/c2.txt" line --no-audio)" ] || broken "a program that says nothing passed (1)"
[ -n "$(verdict "$WORK/always-headless" "$WORK/c3.txt" none "")" ] || broken "a program that is headless whatever it is given passed (2)"
if [ "$BROKEN" != "0" ]; then echo "verify-no-audio: a control is broken (above)"; exit 1; fi

bad="$(verdict "$EXE" "$WORK/with.txt" line --no-audio)"
[ -z "$bad" ] && echo "ok   --no-audio: exit 0 and \"$LINE\"" || { fail "--no-audio:$bad"; tail -n 20 "$WORK/with.txt" >&2; }
bad="$(verdict "$EXE" "$WORK/without.txt" none "")"
[ -z "$bad" ] && echo "ok   no flag: exit 0, and no headless line" || { fail "without the flag:$bad"; tail -n 20 "$WORK/without.txt" >&2; }

[ "$FAILED" = "0" ] || { echo "verify-no-audio: FAILED"; exit 1; }
echo "verify-no-audio: held"

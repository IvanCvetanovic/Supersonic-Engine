#!/usr/bin/env bash
#
# Holds the part of S23's editor wiring no suite can run: what `EditorLayer::BuildUI` does with the XY grid (the one statement that decides WHEN the editor
# emits it: editing, not Play, the View toggle on, a plane view). The grid's lines, thinning, colours and side are `test_camera`'s; the gate on them is `Placement::GridVisible`,
# which `test_camera` holds too, and its call in the viewport half of BuildUI is read by no suite, because no suite can construct the editor. `tests/placement_host.cpp` does, and
# prints how many lines the editor emitted in its last frame (`[PlacementHost] ... gridLines=N`). The editor's PICTURE is not compared: its statistics overlay prints the frame
# time, so two runs of one build differ in a few hundred pixels.
#
#   tools/verify-placement-host.sh --exe build-check/release/tests/placement_host
#
#   (1) 2D scene, Front view, grid on, window 1600x900: exit 0 and gridLines above 0 (how many follows the size of the viewport, which follows the editor's layout: 18 at 1600x900
#       in the default one, 20 at 1280x720; a count of one number would hold the layout, not the wiring)
#   (2) the same, in the Back view:               exit 0 and gridLines above 0
#   (3) the same with the grid off:               exit 0 and gridLines=0
#   (4) a 3D scene, perspective:                  exit 0 and gridLines=0 (the ground grid of the renderer is the 3D view's)
#   (5) the Play control (`--scene` MainScene):   exit 0 and gridLines=0 although the camera is in a plane view (Play never draws the editor's grid), and the run really
#       entered Play (its `[PlayMode] Entering play mode` line is there: a run that never left the editor would draw 0 for another reason)
#   Controls that must fail: a stand-in that prints 18 whatever it is given fails (3), (4) and (5); one that prints 0 whatever it is given fails (1), (2) and (5, which never
#   entered Play); one that exits 1 fails every case; one that prints nothing fails every case.
#
# Every run is made in a scratch project folder (links to assets and tests, as tools/fixtures.py makes one), not in the checkout: the editor reads and writes imgui.ini in the
# working directory, and this script used to delete the developer's own. A panel's first position is remembered there, so each case starts from none.
#
# Needs a window (a display, or xvfb-run: it wraps the host in xvfb-run when there is none); with neither it says NOT CHECKED and exits 77.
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
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-placement-host.sh --exe <placement_host>" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."
ROOT="$(pwd)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/placement-host.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 180)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 180)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

RUNNER=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if command -v xvfb-run >/dev/null 2>&1; then RUNNER=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    else echo "NOT CHECKED - no DISPLAY and no xvfb-run: the placement host was not run. This is not a pass."; exit 77; fi
fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# verdict <program> <out file> <want: a number, or "pos" for above 0> <text the output must hold, or ""> <env assignments...> -- <extra args...>: prints what is wrong, nothing when it is right
verdict() {
    local program="$1" out="$2" want="$3" need="$4"; shift 4
    local envs=()
    while [ "$#" -gt 0 ] && [ "$1" != "--" ]; do envs+=("$1"); shift; done
    [ "$#" -gt 0 ] && shift
    local bad="" code=0
    # A fresh project folder per run: no imgui.ini from the run before (a panel's first position would move the toolbar the host looks at), and none of the developer's.
    local project="$WORK/project"
    rm -rf "$project"; mkdir -p "$project"
    for name in assets tests; do [ -e "$ROOT/$name" ] && ln -s "$ROOT/$name" "$project/$name"; done
    (cd "$project" && env ${envs[@]+"${envs[@]}"} ${RUNNER[@]+"${RUNNER[@]}"} ${STOPPER[@]+"${STOPPER[@]}"} "$program" --hidden --frames 12 --fixed-step --window 1600x900 "$@") > "$out" 2>&1
    code=$?
    [ "$code" = "0" ] || bad="$bad exit status $code (wanted 0);"
    local got
    got="$(sed -n 's/.*\[PlacementHost\].* gridLines=\([0-9][0-9]*\).*/\1/p' "$out" | tail -n 1)"
    if [ -z "$got" ]; then bad="$bad no [PlacementHost] gridLines line;"
    elif [ "$want" = "pos" ]; then [ "$got" -gt 0 ] || bad="$bad gridLines=$got (wanted above 0);"
    elif [ "$got" != "$want" ]; then bad="$bad gridLines=$got (wanted $want);"; fi
    if [ -n "$need" ] && ! grep -qF -- "$need" "$out"; then bad="$bad the output has no '$need';"; fi
    printf '%s' "$bad"
}

# Stand-ins for the controls.
printf '#!/usr/bin/env bash\necho "[PlacementHost] scene=x gridLines=18"\nexit 0\n' > "$WORK/always-18"
printf '#!/usr/bin/env bash\necho "[PlacementHost] scene=x gridLines=0"\nexit 0\n' > "$WORK/always-0"
printf '#!/usr/bin/env bash\necho "[PlacementHost] scene=x gridLines=18"\nexit 1\n' > "$WORK/says-and-fails"
printf '#!/usr/bin/env bash\nexit 0\n' > "$WORK/says-nothing"
chmod +x "$WORK/always-18" "$WORK/always-0" "$WORK/says-and-fails" "$WORK/says-nothing"

P=SUPERSONIC_PLACEMENT_HOST_
CASE1=("${P}SCENE=2d" "${P}VIEW=front" "${P}GRID=on" --)
CASE2=("${P}SCENE=2d" "${P}VIEW=back" "${P}GRID=on" --)
CASE3=("${P}SCENE=2d" "${P}VIEW=front" "${P}GRID=off" --)
CASE4=("${P}SCENE=3d" "${P}VIEW=perspective" "${P}GRID=on" --)
CASE5=("${P}SCENE=none" --)
PLAY=(--scene assets/scenes/MainScene.scene)

# The controls first: each stand-in must be refused by the cases aimed at it.
PLAYED="Entering play mode"
[ -n "$(verdict "$WORK/always-18" "$WORK/c1" 0 "" "${CASE3[@]}")" ] || broken "a host that always prints 18 passed (3)"
[ -n "$(verdict "$WORK/always-18" "$WORK/c2" 0 "" "${CASE4[@]}")" ] || broken "a host that always prints 18 passed (4)"
[ -n "$(verdict "$WORK/always-18" "$WORK/c3" 0 "$PLAYED" "${CASE5[@]}" "${PLAY[@]}")" ] || broken "a host that always prints 18 passed (5)"
[ -n "$(verdict "$WORK/always-0" "$WORK/c4" pos "" "${CASE1[@]}")" ] || broken "a host that always prints 0 passed (1)"
[ -n "$(verdict "$WORK/always-0" "$WORK/c5" pos "" "${CASE2[@]}")" ] || broken "a host that always prints 0 passed (2)"
[ -n "$(verdict "$WORK/always-0" "$WORK/c8" 0 "$PLAYED" "${CASE5[@]}" "${PLAY[@]}")" ] || broken "a host that never entered Play passed (5)"
[ -n "$(verdict "$WORK/says-and-fails" "$WORK/c6" pos "" "${CASE1[@]}")" ] || broken "a host that exits 1 passed (1)"
[ -n "$(verdict "$WORK/says-nothing" "$WORK/c7" 0 "" "${CASE3[@]}")" ] || broken "a host that prints nothing passed (3)"
if [ "$BROKEN" != "0" ]; then echo "verify-placement-host: a control is broken (above)"; exit 1; fi

check() {
    local name="$1" want="$2" need="$3"; shift 3
    local bad
    bad="$(verdict "$EXE" "$WORK/$name.txt" "$want" "$need" "$@")"
    if [ -n "$bad" ]; then fail "$name:$bad"; tail -n 12 "$WORK/$name.txt" >&2; else echo "ok   $name (gridLines $want)"; fi
}
check "1-front-grid-on" pos "" "${CASE1[@]}"
check "2-back-grid-on" pos "" "${CASE2[@]}"
check "3-front-grid-off" 0 "" "${CASE3[@]}"
check "4-3d-perspective" 0 "" "${CASE4[@]}"
check "5-play-control" 0 "$PLAYED" "${CASE5[@]}" "${PLAY[@]}"

if [ "$FAILED" != "0" ]; then echo "verify-placement-host: FAILED"; exit 1; fi
echo "verify-placement-host: held (5 cases, 8 controls refused)"

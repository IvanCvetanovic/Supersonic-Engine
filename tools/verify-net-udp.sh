#!/usr/bin/env bash
#
# Proves the network layer through REAL PROCESSES over REAL UDP (S26, round 3, step 6): two (and then three) processes of `net_peer_host` (tests/net_peer_host.cpp: RunHeadless, a UDP socket on
# 127.0.0.1, a wall clock, the handshake, a LockstepSession) run MainScene for N ticks, each handed the others' inputs only through its socket, and print the hash of the world inside every tick.
# This script requires the lines to be the same. No unit case can see two processes, a real socket or a real clock; this is the one place they meet. It needs no display and no GPU.
#
#   tools/verify-net-udp.sh --exe build-check/release/tests/net_peer_host [--frames 300]
#
#   (1) PLAIN: a host and a joiner. Both exit 0 with a `[Headless] ... result=ok` line; each printed at least FRAMES - 20 tick lines; the ticks they both printed (at least that many) have
#       the SAME hash, tick for tick; and so has the world after the last frame (the `hash=` of the result line: MainScene has no interpolated entity, so H3 does not bite).
#   (2) LOSSY: the same with a `wifi` LinkSimulator over each real socket on the wall clock (SUPERSONIC_NET_LINK=wifi: loss, jitter, reordering and duplicates over a real link).
#   (3) THREE PLAYERS: a host and two joiners; the three logs agree pairwise.
#   (4) THE NEGATIVE CONTROL: the joiner composes player 0's byte at tick 150 flipped (SUPERSONIC_NET_CORRUPT=0:150). The two logs must be the same up to tick 149 and DIFFER at tick 150, and the
#       first difference is exactly 150: a comparison that could not see a difference would pass every run above.
#   Controls of the judge itself, run FIRST and each of which must fail its check (a gate that cannot fail is the failure this repository has shipped before): logs that agree but hold 10 ticks; logs that
#   differ at tick 7; an exit status of 1; no result line; empty logs; a control run that agrees where it must differ, and one that differs a tick late. And one that agrees and must pass.
#   Controls of the programs: a joiner told a port nobody holds (exit 2, `handshake failed`, no tick line), a joiner with another protocol id (not answered: the same), and a joiner offering another
#   world (refused by name). Every one of them under the host's own bounded timeouts, so a hang cannot hang the script.
#
# Binds 127.0.0.1 and ports of the system's choosing only. NOT CHECKED, exit 77, where no UDP socket can be opened (the host says so itself); a host that cannot start is never a pass. Runs from the
# repository root (the host reads assets/scenes/MainScene.scene). About twenty seconds with the tree built.
# Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
FRAMES=300
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --frames) FRAMES="${2:?--frames needs a number}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-net-udp.sh --exe <net_peer_host> [--frames N]" >&2; exit 2; }
case "$FRAMES" in ''|*[!0-9]*) echo "--frames needs a number" >&2; exit 2 ;; esac
[ "$FRAMES" -ge 200 ] || { echo "--frames must be at least 200: the negative control flips a byte at tick 150" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/net-udp.XXXXXX")"
PIDS=()
cleanup() {
    for pid in ${PIDS[@]+"${PIDS[@]}"}; do kill "$pid" 2>/dev/null; done
    rm -rf "$WORK"
}
[ -n "${VERIFY_NET_KEEP:-}" ] && echo "keeping $WORK" >&2
if [ -z "${VERIFY_NET_KEEP:-}" ]; then trap cleanup EXIT; fi

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 120)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 120)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

FAILED=0
BROKEN=0
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

MIN=$((FRAMES - 20))

# ---- The judge: pure functions of two logs and two exit statuses.

# ticks_of <log>: "tick hash" lines, in the order printed.
ticks_of() { sed -n 's/^\[NetTick\] \([0-9][0-9]*\) \([0-9a-f]\{16\}\)$/\1 \2/p' "$1"; }

# compare_ticks <ticks a> <ticks b>: "common=<n> first=<the lowest tick whose hash differs, or none>". A tick only one of them printed is not common.
compare_ticks() {
    awk 'NR == FNR { h[$1] = $2; next }
         { if ($1 in h) { n++; if (h[$1] != $2 && (first == "" || $1 + 0 < first + 0)) first = $1 } }
         END { printf "common=%d first=%s\n", n + 0, (first == "" ? "none" : first) }' "$1" "$2"
}

# result_hash <log>: the `hash=` of the [Headless] result line, or nothing.
result_hash() { sed -n 's/^\[Headless\] .* hash=\([0-9a-f]\{16\}\) result=ok$/\1/p' "$1" | head -n 1; }

# judge <host log> <join log> <host exit> <join exit> <equal | firstdiff:<tick>>: prints what is wrong, nothing when it is right.
judge() {
    local a="$1" b="$2" ca="$3" cb="$4" want="$5" na nb summary common first
    [ "$ca" -eq 0 ] || echo "the first process exited $ca, not 0"
    [ "$cb" -eq 0 ] || echo "the second process exited $cb, not 0"
    grep -q '^\[Headless\] .* result=ok$' "$a" || echo "the first process printed no '[Headless] ... result=ok' line"
    grep -q '^\[Headless\] .* result=ok$' "$b" || echo "the second process printed no '[Headless] ... result=ok' line"
    ticks_of "$a" > "$a.ticks"; ticks_of "$b" > "$b.ticks"
    na="$(wc -l < "$a.ticks")"; nb="$(wc -l < "$b.ticks")"
    [ "$na" -ge "$MIN" ] || echo "the first process printed $na tick lines, fewer than $MIN"
    [ "$nb" -ge "$MIN" ] || echo "the second process printed $nb tick lines, fewer than $MIN"
    summary="$(compare_ticks "$a.ticks" "$b.ticks")"
    common="${summary#common=}"; common="${common%% *}"; first="${summary##*first=}"
    [ "$common" -ge "$MIN" ] || echo "only $common ticks were printed by both, fewer than $MIN"
    case "$want" in
        equal)
            [ "$first" = none ] || echo "the hashes differ at tick $first (of $common in common)"
            local ha hb
            ha="$(result_hash "$a")"; hb="$(result_hash "$b")"
            [ -n "$ha" ] && [ "$ha" = "$hb" ] || echo "the world after the last frame differs: '$ha' and '$hb'" ;;
        firstdiff:*)
            [ "$first" = "${want#firstdiff:}" ] || echo "the first difference is at tick $first, not ${want#firstdiff:}" ;;
    esac
}

# ---- Controls of the judge (each must find a problem; the last one must find none).
fake_log() {   # fake_log <path> <ticks> <flip tick or 0> <result line yes|no>
    local path="$1" n="$2" flip="$3" result="$4" t
    : > "$path"
    for ((t = 0; t < n; t++)); do
        if [ "$t" -eq "$flip" ] && [ "$flip" -ne 0 ]; then printf '[NetTick] %d %016x\n' "$t" $((t * 7919 + 1)) >> "$path"
        else printf '[NetTick] %d %016x\n' "$t" $((t * 7919)) >> "$path"; fi
    done
    [ "$result" = yes ] && echo "[Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=$n ticks=$n recorded=- hash=00000000deadbeef result=ok" >> "$path"
    return 0
}
control() {   # control <name> <expect: problem|none> <a ticks> <a flip> <a result> <b ticks> <b flip> <b result> <ca> <cb> <want>
    local name="$1" expect="$2"; shift 2
    fake_log "$WORK/ca.log" "$1" "$2" "$3"; fake_log "$WORK/cb.log" "$4" "$5" "$6"
    local out; out="$(judge "$WORK/ca.log" "$WORK/cb.log" "$7" "$8" "$9")"
    if [ "$expect" = problem ] && [ -z "$out" ]; then broken "the judge found nothing wrong with: $name"
    elif [ "$expect" = none ] && [ -n "$out" ]; then broken "the judge found a problem with a good pair ($name): $out"; fi
}
control "a good pair" none "$FRAMES" 0 yes "$FRAMES" 0 yes 0 0 equal
control "agreeing logs of 10 ticks" problem 10 0 yes 10 0 yes 0 0 equal
control "logs that differ at tick 7" problem "$FRAMES" 0 yes "$FRAMES" 7 yes 0 0 equal
control "an exit status of 1" problem "$FRAMES" 0 yes "$FRAMES" 0 yes 0 1 equal
control "no result line" problem "$FRAMES" 0 no "$FRAMES" 0 yes 0 0 equal
control "empty logs" problem 0 0 no 0 0 no 0 0 equal
control "agreeing logs where the control must differ" problem "$FRAMES" 0 yes "$FRAMES" 0 yes 0 0 firstdiff:150
control "a difference one tick late" problem "$FRAMES" 0 yes "$FRAMES" 151 yes 0 0 firstdiff:150
control "a difference at the right tick" none "$FRAMES" 0 yes "$FRAMES" 150 yes 0 0 firstdiff:150

# ---- Running real processes.

PEER_ARGS=(--scene assets/scenes/MainScene.scene --frames "$FRAMES")
# start <name> <env assignments, space separated> [extra args]: starts net_peer_host in the background; the pid is in START_PID, its log in $WORK/<name>.log, its status in $WORK/<name>.code
START_PID=0
start() {
    local name="$1" assignments="$2"; shift 2
    # shellcheck disable=SC2086
    ( env $assignments ${STOPPER[@]+"${STOPPER[@]}"} "$EXE" "$@" > "$WORK/$name.log" 2>&1; echo $? > "$WORK/$name.code" ) &
    START_PID=$!
    PIDS+=("$START_PID")
}
# reap <pid> waits for a process this shell started (it must be called directly: in a command substitution it runs in a subshell, which has no such child and returns at once); code_of <name> is its status.
reap() { wait "$1" 2>/dev/null; }
code_of() { cat "$WORK/$1.code" 2>/dev/null || echo 255; }
# wait_port <file> <pid name>: up to 20 s for the host to say where it listens; 0 when it did.
wait_port() {
    local i
    for ((i = 0; i < 200; i++)); do
        [ -s "$1" ] && return 0
        [ -f "$WORK/$2.code" ] && return 1   # the host ended before it said
        sleep 0.1
    done
    return 1
}

NOT_CHECKED=0
# pair <name> <host env> <join env> <want> <players>: one run of a host and (players - 1) joiners; judges each joiner's log against the host's
pair() {
    local name="$1" henv="$2" jenv="$3" want="$4" players="${5:-2}" hpid jpids=() j codes=() problems="" hc
    local port="$WORK/$name.port"
    rm -f "$port" "$WORK/$name-host.code"
    start "$name-host" "SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_PLAYERS=$players SUPERSONIC_NET_PORT_FILE=$port $henv" "${PEER_ARGS[@]}"; hpid=$START_PID
    if ! wait_port "$port" "$name-host"; then
        reap "$hpid"; hc="$(code_of "$name-host")"
        if [ "$hc" -eq 77 ]; then NOT_CHECKED=1; echo "NOT CHECKED - $(grep -m1 'NOT CHECKED' "$WORK/$name-host.log")"; return 0; fi
        fail "($name) the host never said where it listens (exit $hc): $(tail -n 3 "$WORK/$name-host.log" | tr '\n' ' ')"
        return 0
    fi
    for ((j = 1; j < players; j++)); do
        start "$name-join$j" "SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=$(cat "$port") $jenv" "${PEER_ARGS[@]}"; jpids+=("$START_PID")
        sleep 0.1
    done
    for ((j = 1; j < players; j++)); do reap "${jpids[$((j - 1))]}"; codes+=("$(code_of "$name-join$j")"); done
    reap "$hpid"; hc="$(code_of "$name-host")"
    for ((j = 1; j < players; j++)); do
        local out; out="$(judge "$WORK/$name-host.log" "$WORK/$name-join$j.log" "$hc" "${codes[$((j - 1))]}" "$want")"
        [ -z "$out" ] || problems="$problems$([ "$players" -gt 2 ] && echo "[joiner $j] ")$out; "
    done
    if [ -n "$problems" ]; then fail "($name) $problems"; return 0; fi
    local summary; summary="$(compare_ticks "$WORK/$name-host.log.ticks" "$WORK/$name-join1.log.ticks")"
    echo "ok   ($name) $players processes: $summary, exit 0, result hash $(result_hash "$WORK/$name-host.log")"
}

pair "plain" "" "" equal 2
[ "$NOT_CHECKED" -eq 1 ] && exit 77
pair "lossy" "SUPERSONIC_NET_LINK=wifi" "SUPERSONIC_NET_LINK=wifi" equal 2
pair "three" "" "" equal 3
pair "control" "" "SUPERSONIC_NET_CORRUPT=0:150" firstdiff:150 2

# ---- Controls of the programs: a handshake that cannot succeed ends in an error, quickly, and runs no tick.
refused() {   # refused <name> <host env> <join env> <join must say>
    local name="$1" henv="$2" jenv="$3" say="$4" hpid jpid jc hc
    local port="$WORK/$name.port"
    rm -f "$port" "$WORK/$name-host.code"
    start "$name-host" "SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_PORT_FILE=$port SUPERSONIC_NET_TIMEOUT_MS=3000 $henv" "${PEER_ARGS[@]}"; hpid=$START_PID
    if ! wait_port "$port" "$name-host"; then broken "($name) the host did not start"; return 0; fi
    start "$name-join" "SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=$(cat "$port") SUPERSONIC_NET_TIMEOUT_MS=1500 $jenv" "${PEER_ARGS[@]}"; jpid=$START_PID
    reap "$jpid"; jc="$(code_of "$name-join")"; reap "$hpid"; hc="$(code_of "$name-host")"
    local problems=""
    [ "$jc" -eq 2 ] || problems="$problems the joiner exited $jc, not 2;"
    [ "$hc" -eq 2 ] || problems="$problems the host exited $hc, not 2;"
    grep -q "$say" "$WORK/$name-join.log" || problems="$problems the joiner did not say '$say';"
    ! grep -q '^\[NetTick\]' "$WORK/$name-join.log" "$WORK/$name-host.log" || problems="$problems a tick ran;"
    [ -z "$problems" ] && echo "ok   ($name) refused as it must be: joiner exit $jc, host exit $hc, no tick" || fail "($name)$problems"
}
refused "other-protocol" "" "SUPERSONIC_NET_PROTOCOL=7" "handshake failed"
refused "other-world" "" "SUPERSONIC_NET_WORLD=12345" "world"

# A joiner told a port nobody holds.
start "nobody" "SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=127.0.0.1:9 SUPERSONIC_NET_TIMEOUT_MS=1500" "${PEER_ARGS[@]}"; npid=$START_PID
reap "$npid"; nc="$(code_of "nobody")"
if [ "$nc" -eq 2 ] && grep -q "handshake failed" "$WORK/nobody.log" && ! grep -q '^\[NetTick\]' "$WORK/nobody.log"; then echo "ok   (nobody) a joiner told a port nobody holds ends with the handshake's error: exit 2, no tick"
else fail "(nobody) a joiner told a port nobody holds: exit $nc, $(tail -n 2 "$WORK/nobody.log" | tr '\n' ' ')"; fi

if [ "$BROKEN" -ne 0 ]; then echo "tools/verify-net-udp.sh: a control is broken, so this run proves nothing." >&2; exit 1; fi
[ "$FAILED" -eq 0 ] || exit 1
echo "tools/verify-net-udp.sh: every process pair agreed on every tick, the negative control differed at tick 150 and no more, and every control held."
exit 0

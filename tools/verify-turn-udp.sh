#!/usr/bin/env bash
#
# Proves the turn session (HS16) through REAL PROCESSES over REAL UDP: two processes of `turn_peer_host` (tests/turn_peer_host.cpp: a SimulationHost with no window, a UDP socket on
# 127.0.0.1, a wall clock, the handshake, a TurnSession) play a match of turns, each sending its own units about, and print the hash of the world at every tick. No unit case sees two
# processes, a real socket or a process that is killed; this is where they meet. It needs no display and no GPU.
#
#   tools/verify-turn-udp.sh --exe build-check/release/tests/turn_peer_host [--ticks 600]
#
#   (1) PLAIN: a host and a joiner. Both exit 0 with `desync=no dropped=none`, each printed a hash for every tick, the hashes are the same tick for tick and they CHANGE (two worlds that
#       stand still would agree), the commands carried out are the same list at the same ticks on both, and some are each player's.
#   (2) LOSSY: the same behind a `wifi` LinkSimulator over each socket (loss, jitter, reordering), with each log saying the link was in the path and was offered datagrams.
#   (3) THE CONTROL THAT MUST FAIL: the joiner alone moves a unit at tick 200 (SUPERSONIC_TURN_CORRUPT=200). Both processes must exit 1 saying the states differ, and the hashes must first
#       differ at tick 201: a comparison that could not see a difference would pass the legs above.
#   (4) A PLAYER THAT VANISHES: at real time, the joiner is killed (kill -9, by its own process id) once the host has passed tick 60; a host that gives up after 1 s of silence must drop
#       it, finish its ticks and exit 0 with `dropped=1`.
#   (5) INPUT THAT STAYS OPEN: a pair whose stdin is a fifo that never ends, as a person's terminal does; both must still end after their `done` line (NOT CHECKED with no fifo).
#   Controls of the judge itself, run FIRST and each of which must find a problem in fake logs: a short log, a differing hash, hashes that never change, differing command lists, a
#   missing done line, an exit status of 1; and a good pair that must pass.
#
# Binds 127.0.0.1 and ports of the system's choosing only. NOT CHECKED, exit 77, where no UDP socket can be opened or none carries a datagram (the host says so itself). Variables of this
# shell that the program reads are not passed on. About half a minute with the tree built. Exit status: 0 held; 1 a case failed or a control is broken; 77 NOT CHECKED; 2 a usage error.

set -uo pipefail

EXE=""
TICKS=600
INPUT=""   # a pair's stdin (leg 5 sets it): not a variable of the caller's shell that happens to have this name
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --ticks) TICKS="${2:?--ticks needs a number}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "usage: tools/verify-turn-udp.sh --exe <turn_peer_host> [--ticks N]" >&2; exit 2; }
case "$TICKS" in ''|*[!0-9]*) echo "--ticks needs a number" >&2; exit 2 ;; esac
[ "$TICKS" -ge 400 ] || { echo "--ticks must be at least 400: the control moves a unit at tick 200" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

WORK="$(mktemp -d "${TMPDIR:-/tmp}/turn-udp.XXXXXX")"
PIDS=()
cleanup() {
    for pid in ${PIDS[@]+"${PIDS[@]}"}; do kill "$pid" 2>/dev/null; done
    rm -rf "$WORK"
}
trap cleanup EXIT

STOPPER=()
if command -v timeout >/dev/null 2>&1; then STOPPER=(timeout 120)
elif command -v gtimeout >/dev/null 2>&1; then STOPPER=(gtimeout 120)
else echo "note: no timeout(1) or gtimeout here: a program that hangs would hang this script (install coreutils)." >&2; fi

CLEAN=(env -u SUPERSONIC_TURN_ROLE -u SUPERSONIC_TURN_PEER -u SUPERSONIC_TURN_PLAYERS -u SUPERSONIC_TURN_BIND -u SUPERSONIC_TURN_PORT -u SUPERSONIC_TURN_PORT_FILE -u SUPERSONIC_TURN_TICKS
       -u SUPERSONIC_TURN_PACE -u SUPERSONIC_TURN_LINK -u SUPERSONIC_TURN_DROP_MS -u SUPERSONIC_TURN_DROP_AI -u SUPERSONIC_TURN_TIMEOUT_MS -u SUPERSONIC_TURN_BOT -u SUPERSONIC_TURN_CORRUPT)

FAILED=0
BROKEN=0
NOTCHECKED=""
fail() { echo "FAIL $*" >&2; FAILED=1; }
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# A Windows build writes CR LF to a redirected stream, and the patterns below end at the end of a line, so every log is made LF once its process has ended.
lf_only() { tr -d '\r' < "$1" > "$1.lf" && mv "$1.lf" "$1"; }
printf 'result=ok\r\n' > "$WORK/crlf.log"; lf_only "$WORK/crlf.log"
grep -q '^result=ok$' "$WORK/crlf.log" || broken "a log with CR LF line ends was not made LF"

# ---- The judge: pure functions of two logs and two exit statuses.
ticks_of() { sed -n 's/^\[TurnTick\] \([0-9][0-9]*\) \([0-9a-f]\{16\}\)$/\1 \2/p' "$1"; }
cmds_of() { grep '^\[TurnCmd\] ' "$1" || true; }
first_difference() {
    awk 'NR == FNR { h[$1] = $2; next }
         { if ($1 in h && h[$1] != $2 && (first == "" || $1 + 0 < first + 0)) first = $1 }
         END { print (first == "" ? "none" : first) }' "$1" "$2"
}

# judge <host log> <join log> <host exit> <join exit>: what is wrong with a pair that must agree; nothing when it is right.
judge() {
    local a="$1" b="$2"
    [ "$3" -eq 0 ] || echo "the host exited $3, not 0"
    [ "$4" -eq 0 ] || echo "the joiner exited $4, not 0"
    local log name
    for name in host joiner; do
        log="$a"; [ "$name" = joiner ] && log="$b"
        grep -q "^\[TurnPeer\] done .* desync=no dropped=none " "$log" || echo "the $name printed no 'done' line with desync=no dropped=none"
        ticks_of "$log" > "$log.ticks"
        [ "$(wc -l < "$log.ticks")" -ge "$TICKS" ] || echo "the $name printed $(wc -l < "$log.ticks") tick lines, fewer than $TICKS"
        [ "$(awk '{print $2}' "$log.ticks" | sort -u | wc -l)" -ge 100 ] || echo "the $name's world hardly moved: fewer than 100 different hashes"
        cmds_of "$log" > "$log.cmds"
        grep -q ' player=0 ' "$log.cmds" && grep -q ' player=1 ' "$log.cmds" || echo "the $name carried out no command of one of the players"
    done
    local first; first="$(first_difference "$a.ticks" "$b.ticks")"
    [ "$first" = none ] || echo "the hashes differ at tick $first"
    cmp -s "$a.cmds" "$b.cmds" || echo "the two carried out different commands"
}

# ---- Controls of the judge.
fake() {   # fake <path> <ticks> <differ at tick or 0> <moving yes|no> <commands: both|one|shifted> <done yes|no>
    local path="$1" n="$2" flip="$3" moving="$4" cmds="$5" done="$6" t h
    : > "$path"
    for ((t = 0; t < n; t++)); do
        h=$((t * 7919)); [ "$moving" = no ] && h=1
        [ "$flip" -ne 0 ] && [ "$t" -eq "$flip" ] && h=$((h + 1))
        printf '[TurnTick] %d %016x\n' "$t" "$h" >> "$path"
    done
    case "$cmds" in
        both) printf '[TurnCmd] tick=12 player=0 type=2 sequence=1\n[TurnCmd] tick=12 player=1 type=2 sequence=1\n' >> "$path" ;;
        one) printf '[TurnCmd] tick=12 player=0 type=2 sequence=1\n' >> "$path" ;;
        shifted) printf '[TurnCmd] tick=18 player=0 type=2 sequence=1\n[TurnCmd] tick=18 player=1 type=2 sequence=1\n' >> "$path" ;;
    esac
    [ "$done" = yes ] && echo "[TurnPeer] done slot=0 ticks=$n turns=1 waitedFrames=0 desync=no dropped=none linkOffered=0" >> "$path"
    return 0
}
control() {   # control <name> <problem|none> <b ticks> <b flip> <b moving> <b cmds> <b done> <ca> <cb>
    local name="$1" expect="$2"
    fake "$WORK/ca.log" "$TICKS" 0 yes both yes
    fake "$WORK/cb.log" "$3" "$4" "$5" "$6" "$7"
    local out; out="$(judge "$WORK/ca.log" "$WORK/cb.log" "$8" "$9")"
    if [ "$expect" = problem ] && [ -z "$out" ]; then broken "the judge found nothing wrong with: $name"
    elif [ "$expect" = none ] && [ -n "$out" ]; then broken "the judge found a problem with a good pair: $out"; fi
}
control "a good pair" none "$TICKS" 0 yes both yes 0 0
control "a short log" problem 10 0 yes both yes 0 0
control "a hash that differs at tick 7" problem "$TICKS" 7 yes both yes 0 0
control "a world that stands still" problem "$TICKS" 0 no both yes 0 0
control "one player's commands missing" problem "$TICKS" 0 yes one yes 0 0
control "commands a turn late" problem "$TICKS" 0 yes shifted yes 0 0
control "no done line" problem "$TICKS" 0 yes both no 0 0
control "an exit status of 1" problem "$TICKS" 0 yes both yes 0 1

# ---- The pairs.
# start_pair <name> <host env...> -- <join env...>: runs a host and a joiner to the end; sets HOST_EXIT and JOIN_EXIT, logs in $WORK/<name>.{host,join}.log. 77 sets NOTCHECKED.
start_pair() {
    local name="$1"; shift
    local host_env=() join_env=()
    while [ "$#" -gt 0 ] && [ "$1" != -- ]; do host_env+=("$1"); shift; done
    shift
    join_env=("$@")
    local hlog="$WORK/$name.host.log" jlog="$WORK/$name.join.log" port="$WORK/$name.port"
    ${STOPPER[@]+"${STOPPER[@]}"} "${CLEAN[@]}" SUPERSONIC_TURN_ROLE=host SUPERSONIC_TURN_TICKS="$TICKS" SUPERSONIC_TURN_PORT_FILE="$port" ${host_env[@]+"${host_env[@]}"} "$EXE" > "$hlog" 2>&1 < "${INPUT:-/dev/null}" &
    local hp=$!
    PIDS+=("$hp")
    local waited=0
    while [ ! -s "$port" ] && [ "$waited" -lt 100 ] && kill -0 "$hp" 2>/dev/null; do sleep 0.1; waited=$((waited + 1)); done
    if [ ! -s "$port" ]; then
        wait "$hp"; HOST_EXIT=$?; JOIN_EXIT=1
        [ "$HOST_EXIT" -eq 77 ] && NOTCHECKED="$NOTCHECKED $name" || { fail "$name: the host never wrote its port: $(tail -n 3 "$hlog")"; }
        return 1
    fi
    ${STOPPER[@]+"${STOPPER[@]}"} "${CLEAN[@]}" SUPERSONIC_TURN_ROLE=join SUPERSONIC_TURN_TICKS="$TICKS" SUPERSONIC_TURN_PEER="$(head -n 1 "$port")" ${join_env[@]+"${join_env[@]}"} "$EXE" > "$jlog" 2>&1 < "${INPUT:-/dev/null}" &
    local jp=$!
    PIDS+=("$jp")
    wait "$jp"; JOIN_EXIT=$?
    wait "$hp"; HOST_EXIT=$?
    lf_only "$hlog"; lf_only "$jlog"
    if [ "$HOST_EXIT" -eq 77 ] || [ "$JOIN_EXIT" -eq 77 ]; then NOTCHECKED="$NOTCHECKED $name"; return 1; fi
    return 0
}

# (1) PLAIN
if start_pair plain SUPERSONIC_TURN_PACE=0 -- SUPERSONIC_TURN_PACE=0; then
    out="$(judge "$WORK/plain.host.log" "$WORK/plain.join.log" "$HOST_EXIT" "$JOIN_EXIT")"
    if [ -n "$out" ]; then fail "plain: $out"; else echo "ok   plain: two processes, $TICKS ticks, one hash at every tick"; fi
fi

# (2) LOSSY
if start_pair wifi SUPERSONIC_TURN_PACE=0 SUPERSONIC_TURN_LINK=wifi -- SUPERSONIC_TURN_PACE=0 SUPERSONIC_TURN_LINK=wifi; then
    out="$(judge "$WORK/wifi.host.log" "$WORK/wifi.join.log" "$HOST_EXIT" "$JOIN_EXIT")"
    for side in host join; do
        grep -q 'behind a LinkSimulator, preset wifi' "$WORK/wifi.$side.log" || out="$out
the $side did not say it was behind the link"
        grep -q ' linkOffered=[1-9]' "$WORK/wifi.$side.log" || out="$out
the $side's link was offered no datagram"
    done
    if [ -n "$out" ]; then fail "wifi: $out"; else echo "ok   wifi: the same behind a lossy link"; fi
fi

# (3) THE CONTROL: one process moves a unit at tick 200.
if start_pair corrupt SUPERSONIC_TURN_PACE=0 -- SUPERSONIC_TURN_PACE=0 SUPERSONIC_TURN_CORRUPT=200; then
    ticks_of "$WORK/corrupt.host.log" > "$WORK/corrupt.host.ticks"
    ticks_of "$WORK/corrupt.join.log" > "$WORK/corrupt.join.ticks"
    first="$(first_difference "$WORK/corrupt.host.ticks" "$WORK/corrupt.join.ticks")"
    if [ "$HOST_EXIT" -ne 1 ] || [ "$JOIN_EXIT" -ne 1 ]; then fail "corrupt: both must exit 1 when the worlds part; the host exited $HOST_EXIT and the joiner $JOIN_EXIT"
    elif ! grep -q "players' states differ" "$WORK/corrupt.host.log" || ! grep -q "players' states differ" "$WORK/corrupt.join.log"; then fail "corrupt: a process exited 1 without saying the states differ"
    elif [ "$first" != 201 ]; then fail "corrupt: the hashes first differ at tick $first, not 201"
    else echo "ok   corrupt: both stopped saying the states differ, first at tick 201"; fi
fi

# (4) A PLAYER THAT VANISHES, at real time.
drop_leg() {
    local hlog="$WORK/drop.host.log" jlog="$WORK/drop.join.log" port="$WORK/drop.port"
    ${STOPPER[@]+"${STOPPER[@]}"} "${CLEAN[@]}" SUPERSONIC_TURN_ROLE=host SUPERSONIC_TURN_TICKS="$TICKS" SUPERSONIC_TURN_DROP_MS=1000 SUPERSONIC_TURN_PORT_FILE="$port" "$EXE" > "$hlog" 2>&1 < /dev/null &
    local hp=$!
    PIDS+=("$hp")
    local waited=0
    while [ ! -s "$port" ] && [ "$waited" -lt 100 ] && kill -0 "$hp" 2>/dev/null; do sleep 0.1; waited=$((waited + 1)); done
    if [ ! -s "$port" ]; then
        wait "$hp"; local code=$?
        [ "$code" -eq 77 ] && NOTCHECKED="$NOTCHECKED drop" || fail "drop: the host never wrote its port"
        return
    fi
    # No timeout(1) around the joiner, so that the process id is the program's own and the kill takes it; its own waits are bounded.
    "${CLEAN[@]}" SUPERSONIC_TURN_ROLE=join SUPERSONIC_TURN_TICKS="$TICKS" SUPERSONIC_TURN_PEER="$(head -n 1 "$port")" SUPERSONIC_TURN_TIMEOUT_MS=10000 "$EXE" > "$jlog" 2>&1 < /dev/null &
    local jp=$!
    PIDS+=("$jp")
    waited=0
    while ! grep -q '^\[TurnTick\] 60 ' "$hlog" && [ "$waited" -lt 300 ] && kill -0 "$hp" 2>/dev/null; do sleep 0.1; waited=$((waited + 1)); done
    kill -9 "$jp" 2>/dev/null
    wait "$jp" 2>/dev/null
    wait "$hp"; local code=$?
    lf_only "$hlog"
    if [ "$code" -ne 0 ]; then fail "drop: the host exited $code after the joiner was killed: $(grep '^\[TurnPeer\]' "$hlog" | tail -n 3)"
    elif ! grep -q "^\[TurnPeer\] done slot=0 ticks=[0-9]* .* desync=no dropped=1 " "$hlog"; then fail "drop: the host's done line does not say it dropped player 1: $(grep '^\[TurnPeer\] done' "$hlog")"
    else echo "ok   drop: the host gave up on the killed player and finished its ticks"; fi
}
drop_leg

# (5) INPUT THAT STAYS OPEN, as a person's terminal does: both must end after their `done` line. A fifo held open for writing never ends.
if mkfifo "$WORK/held" 2>/dev/null; then
    exec 9<> "$WORK/held"
    if INPUT="$WORK/held" start_pair open SUPERSONIC_TURN_PACE=0 -- SUPERSONIC_TURN_PACE=0; then
        out="$(judge "$WORK/open.host.log" "$WORK/open.join.log" "$HOST_EXIT" "$JOIN_EXIT")"
        if [ -n "$out" ]; then fail "open: $out"; else echo "ok   open: both end with their input still open"; fi
    fi
    exec 9>&-
else
    NOTCHECKED="$NOTCHECKED open(no-fifo)"
fi

if [ "$BROKEN" -ne 0 ] || [ "$FAILED" -ne 0 ]; then
    echo "turn-udp: FAILED" >&2
    exit 1
fi
if [ -n "$NOTCHECKED" ]; then
    echo "turn-udp: NOT CHECKED (no UDP socket or no datagram carried):$NOTCHECKED" >&2
    exit 77
fi
echo "turn-udp: two processes agree, and one that differs is found"

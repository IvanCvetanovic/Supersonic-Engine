#!/usr/bin/env bash
#
# Proves the network layer through REAL PROCESSES over REAL UDP (S26, round 3, step 6): two (and then three) processes of `net_peer_host` (tests/net_peer_host.cpp: RunHeadless, a UDP socket on
# 127.0.0.1, a wall clock, the handshake, a LockstepSession) run MainScene for N ticks, each handed the others' inputs only through its socket, and print the hash of the world inside every tick.
# This script requires the lines to be the same. No unit case can see two processes, a real socket or a real clock; this is the one place they meet. It needs no display and no GPU.
#
#   tools/verify-net-udp.sh --exe build-check/release/tests/net_peer_host [--frames 300]
#
#   (1) PLAIN: a host and a joiner. Both exit 0 with a `[Headless] ... result=ok` line; each printed at least FRAMES - 20 tick lines; the ticks they both printed (at least that many) have
#       the SAME hash, tick for tick; and so has the world after the last frame (the `hash=` of the result line: MainScene has no interpolated entity, so H3 does not bite). Both processes are told
#       an input delay of 2 (SUPERSONIC_NET_DELAY=2), and then the first 300 hashes of the host's log must be THE ORACLE'S: FNV-1a over them is `9081c46be205e070`, the number test_netproof pins for
#       one lone host handed what two players sent with two ticks of lead-in. Two processes that agree with EACH OTHER prove nothing about a defect they share (an engine that swapped two players'
#       inputs at tick 60 passed every comparison of this script until the oracle was added); this is the comparison with something that is not them.
#   (2) LOSSY: the same with a `wifi` LinkSimulator over each real socket on the wall clock (SUPERSONIC_NET_LINK=wifi: loss, jitter, reordering and duplicates over a real link). Each log must say
#       the socket was put behind the simulator and its `[NetPeer] done` line must say the simulator was offered datagrams, and the two together must say it damaged some: a run whose link was never
#       in the path agrees as well (a process that ignored the variable passed this leg). The other pairs must say there was no link.
#   (3) THREE PLAYERS: a host and two joiners; the three logs agree pairwise.
#   (4) THE NEGATIVE CONTROL: the joiner composes player 0's byte at tick 150 flipped (SUPERSONIC_NET_CORRUPT=0:150). The two logs must be the same up to tick 149 and DIFFER at tick 150, and the
#       first difference is exactly 150: a comparison that could not see a difference would pass every run above.
#   (5) RECORDED: the host of a pair runs with --record, and the same program replays that file (--replay) with no network: it must exit 0, say it reproduced every tick the file holds, open no socket,
#       and print the recorded run's hash at every tick. A peer that cannot replay its own recording is the one a game would copy.
#   Controls of the judge itself, run FIRST and each of which must fail its check (a gate that cannot fail is the failure this repository has shipped before): logs that agree but hold 10 ticks; logs that
#   differ at tick 7; an exit status of 1; no result line; empty logs; a control run that agrees where it must differ, and one that differs a tick late; a trail that is not the oracle's, one with a gap
#   and one that is short; a run over wifi whose log has no link line, one whose simulator was offered nothing and a pair that damaged nothing; a link line where none was asked for; a replay that
#   exited 2, gave no result line, did not say it reproduced, differed at a tick, ran ten ticks or opened a socket. And the ones that agree and must pass.
#   Controls of the programs: a joiner told a port nobody holds (exit 2, `handshake failed`, no tick line), a joiner with another protocol id (not answered: the same), and a joiner offering another
#   world (refused by name); a number that is not a number or a port over 65535 (exit 2 naming the variable); and the variables of this script's own environment, which are NOT passed on (a stale
#   SUPERSONIC_NET_PORT of a shell would otherwise be read by every process). Every one of them under the host's own bounded timeouts, so a hang cannot hang the script.
#
# Binds 127.0.0.1 and ports of the system's choosing only. NOT CHECKED, exit 77, where no UDP socket can be opened (the host says so itself) and where ANY pair, not only the first, could not run: a
# host that cannot start is never a pass, and the script ends 77 naming the pairs that did not run rather than saying every pair agreed. Runs from the repository root (the host reads
# assets/scenes/MainScene.scene). About twenty seconds with the tree built.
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
[ "$FRAMES" -ge 300 ] || { echo "--frames must be at least 300: the oracle's trail is 300 ticks long (and the negative control flips a byte at tick 150)" >&2; exit 2; }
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

# A Windows build writes CR LF to a redirected stream, and the patterns below end at the end of a line, so every log is made LF as soon as its process has ended.
lf_only() { tr -d '\r' < "$1" > "$1.lf" && mv "$1.lf" "$1"; }
printf 'result=ok\r\n' > "$WORK/crlf.log"; lf_only "$WORK/crlf.log"
grep -q '^result=ok$' "$WORK/crlf.log" || broken "a log with CR LF line ends was not made LF"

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

# ---- The oracle, and the link: more of the judge.

# The hash of one lone host handed what two players sent with two ticks of lead-in, for 300 ticks: FNV-1a over the eight bytes (low first) of each tick's hash. tests/test_netproof.cpp pins it
# (testWhatTheLoneHostRunsIsPinnedAndAPerfectLinkRunsIt, `[netproof] oracle players=2 delay=2 ticks=300 digest=...`), equal under GCC and Clang.
ORACLE_DIGEST="9081c46be205e070"

# trail_digest <ticks file>: the FNV-1a of the first 300 hashes, or `short` / `gap` when the file does not hold ticks 0 to 299 in order. bash's integers are 64 bits and wrap, which is what FNV needs.
trail_digest() {
    local file="$1" h=$((0xCBF29CE484222325)) prime=$((0x100000001B3)) tick hash v b n=0
    while read -r tick hash; do
        [ "$n" -lt 300 ] || break
        [ "$tick" -eq "$n" ] || { echo gap; return; }
        v=$((16#$hash))
        for ((b = 0; b < 8; b++)); do h=$(( (h ^ ((v >> (8 * b)) & 255)) * prime )); done
        n=$((n + 1))
    done < "$file"
    [ "$n" -eq 300 ] || { echo short; return; }
    printf '%016x' "$h"
}
# oracle_problems <ticks file>: what is wrong with a trail against the oracle, nothing when it is the oracle's.
oracle_problems() {
    local d; d="$(trail_digest "$1")"
    case "$d" in
        short) echo "the log holds fewer than 300 ticks counted from tick 0: the oracle's trail cannot be compared" ;;
        gap) echo "the log's ticks do not begin at 0 and run on without a gap: the oracle's trail cannot be compared" ;;
        "$ORACLE_DIGEST") ;;
        *) echo "the first 300 hashes are not the lone host's (their digest is $d, the oracle's is $ORACLE_DIGEST)" ;;
    esac
}

# link_problems <log> <wifi|none>: whether the log says the socket was behind a LinkSimulator of that preset, or behind none, and that a simulator was offered datagrams.
link_problems() {
    local log="$1" want="$2" offered
    if [ "$want" = none ]; then
        ! grep -q 'the socket is behind a LinkSimulator' "$log" || echo "a LinkSimulator was in the path of a process that was to have none"
        return 0
    fi
    grep -q "^\[NetPeer\] the socket is behind a LinkSimulator, preset $want\$" "$log" || { echo "no '[NetPeer] the socket is behind a LinkSimulator, preset $want' line: the link was not put in the path"; return 0; }
    offered="$(sed -n 's/^\[NetPeer\] done .* linkOffered=\([0-9][0-9]*\) .*$/\1/p' "$log" | head -n 1)"
    [ -n "$offered" ] && [ "$offered" -gt 0 ] || echo "the link was offered no datagram ('$offered')"
}
# damage_total <logs>: the datagrams the simulators dropped, duplicated or reordered, summed over the `[NetPeer] done` lines.
damage_total() { sed -n 's/^\[NetPeer\] done .* linkDamaged=\([0-9][0-9]*\)$/\1/p' "$@" | awk '{ n += $1 } END { print n + 0 }'; }

# link_run_problems <wifi|none> <logs>: what is wrong with the logs of one pair against the link it was given: each log's own link lines and, over a link, that the pair damaged something.
link_run_problems() {
    local link="$1" log out problems=""
    shift
    for log in "$@"; do
        out="$(link_problems "$log" "$link")"
        [ -z "$out" ] || problems="$problems$(basename "$log"): $out; "
    done
    if [ "$link" != none ] && [ "$(damage_total "$@")" -eq 0 ]; then problems="${problems}the link damaged no datagram in the whole run (a link that does nothing is no link); "; fi
    printf '%s' "$problems"
}

# delay_problems <ticks> <logs>: the logs that do not say the process ran at the input delay it was told (a variable that did nothing would agree with the delay a loopback measures, which is 2).
delay_problems() {
    local want="$1" log
    shift
    for log in "$@"; do grep -q "^\\[NetPeer\\] role=.* inputDelay=$want " "$log" || printf '%s did not run at the input delay of %s it was told; ' "$(basename "$log")" "$want"; done
}

link_control() {   # link_control <name> <expect problem|none> <preset wanted> <log text>
    printf '%s\n' "$4" > "$WORK/link.log"
    local out; out="$(link_problems "$WORK/link.log" "$3")"
    if [ "$2" = problem ] && [ -z "$out" ]; then broken "the link judge found nothing wrong with: $1"
    elif [ "$2" = none ] && [ -n "$out" ]; then broken "the link judge found a problem with a good log ($1): $out"; fi
}
WIFI_LINE="[NetPeer] the socket is behind a LinkSimulator, preset wifi"
done_line() { echo "[NetPeer] done slot=0 ticks=300 waitedFrames=1 stalledFrames=0 stalls=0 refusedSource=0 conflicts=0 composed=300 localRefused=0 linkOffered=$1 linkReleased=$1 linkDamaged=$2"; }
link_control "a wifi log with its link line and datagrams" none wifi "$WIFI_LINE
$(done_line 500 5)"
link_control "a wifi log with no link line" problem wifi "$(done_line 500 5)"
link_control "a wifi log whose simulator was offered nothing" problem wifi "$WIFI_LINE
$(done_line 0 0)"
link_control "a wifi log with no done line" problem wifi "$WIFI_LINE"
link_control "a link line where none was asked for" problem none "$WIFI_LINE
$(done_line 500 5)"
link_control "a log with no link where none was asked for" none none "$(done_line 0 0)"
for t in 0 5; do
    done_line 500 "$t" > "$WORK/damage$t.log"
done
[ "$(damage_total "$WORK/damage0.log" "$WORK/damage0.log")" -eq 0 ] || broken "the damage total of two logs with none is not 0"
[ "$(damage_total "$WORK/damage0.log" "$WORK/damage5.log")" -eq 5 ] || broken "the damage total of logs with 0 and 5 is not 5"
# The pair's own use of them: two wifi logs that were offered datagrams and damaged none must be refused, and a pair that damaged some must pass; a link line in a pair that was to have none is refused.
for t in 0 5; do printf '%s\n%s\n' "$WIFI_LINE" "$(done_line 500 "$t")" > "$WORK/wifi$t.log"; done
[ -n "$(link_run_problems wifi "$WORK/wifi0.log" "$WORK/wifi0.log")" ] || broken "a pair over wifi whose link damaged nothing was accepted"
[ -z "$(link_run_problems wifi "$WORK/wifi0.log" "$WORK/wifi5.log")" ] || broken "a pair over wifi whose link damaged some was refused: $(link_run_problems wifi "$WORK/wifi0.log" "$WORK/wifi5.log")"
[ -n "$(link_run_problems none "$WORK/wifi5.log")" ] || broken "a link line in a pair that was to have none was accepted"
printf '[NetPeer] role=host slot=0 players=2 start=0 rtt=90us jitter=3us inputDelay=3 local=127.0.0.1:1\n' > "$WORK/delay3.log"
[ -n "$(delay_problems 2 "$WORK/delay3.log")" ] || broken "a process that ran at a delay of 3 was accepted for a delay of 2"
[ -z "$(delay_problems 3 "$WORK/delay3.log")" ] || broken "a process that ran at a delay of 3 was refused for a delay of 3"
[ -n "$(delay_problems 3 "$WORK/delay3.log" "$WORK/wifi5.log")" ] || broken "a log with no role line was accepted for a delay"

# The oracle's judge: a log of ticks whose hashes are not the oracle's, one with a gap and one that is short must each be refused.
fake_log "$WORK/oracle.log" 300 0 no; ticks_of "$WORK/oracle.log" > "$WORK/oracle.ticks"
[ -n "$(oracle_problems "$WORK/oracle.ticks")" ] || broken "the oracle's judge accepted a trail that is not the oracle's"
fake_log "$WORK/oracle.log" 299 0 no; ticks_of "$WORK/oracle.log" > "$WORK/oracle.ticks"
[ "$(trail_digest "$WORK/oracle.ticks")" = short ] || broken "the oracle's judge did not call 299 ticks short"
fake_log "$WORK/oracle.log" 300 0 no; ticks_of "$WORK/oracle.log" | sed 's/^100 /101 /' > "$WORK/oracle.ticks"
[ "$(trail_digest "$WORK/oracle.ticks")" = gap ] || broken "the oracle's judge did not call a missing tick a gap"
# And the digest itself is the digest: bash's wrapping 64-bit arithmetic against two values made independently (python3, FNV-1a over the eight bytes low first of 300 hashes), one of small hashes and one
# whose high bit is set in most (the sign is where bash's integers could differ from FNV's unsigned ones).
fake_log "$WORK/oracle.log" 300 0 no; ticks_of "$WORK/oracle.log" > "$WORK/oracle.ticks"
[ "$(trail_digest "$WORK/oracle.ticks")" = b2c5420dbfa94321 ] || broken "the digest of 300 small hashes is not the independent value (got $(trail_digest "$WORK/oracle.ticks"))"
for ((t = 0; t < 300; t++)); do printf '%d %016x\n' "$t" $((t * 0x1E3779B97F4A7C15 + t * 0x8000000000000000)); done > "$WORK/oracle.ticks"
[ "$(trail_digest "$WORK/oracle.ticks")" = acaa9a191fe48c04 ] || broken "the digest of 300 large hashes is not the independent value (got $(trail_digest "$WORK/oracle.ticks"))"

# replay_problems <recorded log> <replay log> <replay exit> <ticks in the file>: what is wrong with a --replay of a recorded peer. It must exit 0 with `result=ok`, say it reproduced every tick the file holds, open
# no socket, and print for every tick the hash the recorded run printed.
replay_problems() {
    local a="$1" b="$2" code="$3" held="$4" summary common first
    [ "$code" -eq 0 ] || echo "the replay exited $code, not 0"
    grep -q '^\[Headless\] .* result=ok$' "$b" || echo "the replay printed no '[Headless] ... result=ok' line"
    grep -q "Replay reproduced $held of $held recorded tick" "$b" || echo "the replay did not say it reproduced $held of $held ticks"
    ! grep -q '^\[NetPeer\] listening on' "$b" || echo "the replay opened a socket"
    ticks_of "$a" > "$a.ticks"; ticks_of "$b" > "$b.ticks"
    summary="$(compare_ticks "$a.ticks" "$b.ticks")"
    common="${summary#common=}"; common="${common%% *}"; first="${summary##*first=}"
    [ "$first" = none ] || echo "the replay's hash differs at tick $first"
    [ "$common" -eq "$held" ] || echo "$common ticks were printed by both, not the $held the file holds"
}
# held_ticks <recording>: the ticks a recording holds, as its `ticks <n>` line says (a tick in which nothing changed has no line of its own).
held_ticks() { sed -n 's/^ticks \([0-9][0-9]*\)$/\1/p' "$1" 2>/dev/null; }

replay_control() {   # replay_control <name> <expect problem|none> <ticks> <flip> <result yes|no> <exit> <extra line>
    local name="$1" expect="$2"
    fake_log "$WORK/ra.log" "$FRAMES" 0 yes; fake_log "$WORK/rb.log" "$3" "$4" "$5"
    printf '%s\n' "$7" >> "$WORK/rb.log"
    local out; out="$(replay_problems "$WORK/ra.log" "$WORK/rb.log" "$6" "$FRAMES")"
    if [ "$expect" = problem ] && [ -z "$out" ]; then broken "the replay judge found nothing wrong with: $name"
    elif [ "$expect" = none ] && [ -n "$out" ]; then broken "the replay judge found a problem with a good replay ($name): $out"; fi
}
REPRODUCED="Replay reproduced $FRAMES of $FRAMES recorded tick(s) across 6 checkpoint(s)."
replay_control "a good replay" none "$FRAMES" 0 yes 0 "$REPRODUCED"
replay_control "a replay that exited 2" problem "$FRAMES" 0 yes 2 "$REPRODUCED"
replay_control "a replay with no result line" problem "$FRAMES" 0 no 0 "$REPRODUCED"
replay_control "a replay that did not say it reproduced" problem "$FRAMES" 0 yes 0 ""
replay_control "a replay with another hash at tick 7" problem "$FRAMES" 7 yes 0 "$REPRODUCED"
replay_control "a replay of 10 ticks" problem 10 0 yes 0 "$REPRODUCED"
replay_control "a replay that opened a socket" problem "$FRAMES" 0 yes 0 "$REPRODUCED
[NetPeer] listening on 127.0.0.1:1"

# ---- Running real processes.

PEER_ARGS=(--scene assets/scenes/MainScene.scene --frames "$FRAMES")
# The variables net_peer_host reads, which a process of this script never inherits: a stale one of the caller's shell (SUPERSONIC_NET_BIND=0.0.0.0, a link left over from another run) would change every
# process silently, and the header says this script binds 127.0.0.1 and nothing else.
UNSET=()
for v in ROLE PLAYERS PEER PORT BIND PORT_FILE LINK CORRUPT PROTOCOL WORLD TIMEOUT_MS DELAY; do UNSET+=(-u "SUPERSONIC_NET_$v"); done
# start <name> <env assignments, space separated> [extra args]: starts net_peer_host in the background; the pid is in START_PID, its log in $WORK/<name>.log, its status in $WORK/<name>.code
START_PID=0
start() {
    local name="$1" assignments="$2"; shift 2
    # shellcheck disable=SC2086
    ( env "${UNSET[@]}" $assignments ${STOPPER[@]+"${STOPPER[@]}"} "$EXE" "$@" > "$WORK/$name.log" 2>&1; code=$?; lf_only "$WORK/$name.log"; echo "$code" > "$WORK/$name.code" ) &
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
NOT_RUN=""
# pair <name> <host env> <join env> <want> <players> <link: none|wifi> <oracle: yes|no> <delay>: one run of a host and (players - 1) joiners; judges each joiner's log against the host's, the logs against
# the link the pair was given (and, over a link, that it damaged something), when asked the host's trail against the oracle's, and, when a delay is given, that every process says it ran at it
pair() {
    local name="$1" henv="$2" jenv="$3" want="$4" players="${5:-2}" link="${6:-none}" oracle="${7:-no}" delay="${8:-}" hpid jpids=() j codes=() problems="" hc
    local port="$WORK/$name.port"
    rm -f "$port" "$WORK/$name-host.code"
    start "$name-host" "SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_PLAYERS=$players SUPERSONIC_NET_PORT_FILE=$port $henv" "${PEER_ARGS[@]}"; hpid=$START_PID
    if ! wait_port "$port" "$name-host"; then
        reap "$hpid"; hc="$(code_of "$name-host")"
        if [ "$hc" -eq 77 ]; then NOT_CHECKED=1; NOT_RUN="$NOT_RUN $name"; echo "NOT CHECKED ($name) - $(grep -m1 'NOT CHECKED' "$WORK/$name-host.log")"; return 0; fi
        fail "($name) the host never said where it listens (exit $hc): $(tail -n 3 "$WORK/$name-host.log" | tr '\n' ' ')"
        return 0
    fi
    for ((j = 1; j < players; j++)); do
        start "$name-join$j" "SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=$(cat "$port") $jenv" "${PEER_ARGS[@]}"; jpids+=("$START_PID")
        sleep 0.1
    done
    for ((j = 1; j < players; j++)); do reap "${jpids[$((j - 1))]}"; codes+=("$(code_of "$name-join$j")"); done
    reap "$hpid"; hc="$(code_of "$name-host")"
    # A joiner that could not open its socket after the host did: not a pass, and not a disagreement either.
    for ((j = 1; j < players; j++)); do
        if [ "${codes[$((j - 1))]}" -eq 77 ]; then NOT_CHECKED=1; NOT_RUN="$NOT_RUN $name"; echo "NOT CHECKED ($name) - $(grep -m1 'NOT CHECKED' "$WORK/$name-join$j.log")"; return 0; fi
    done
    for ((j = 1; j < players; j++)); do
        local out; out="$(judge "$WORK/$name-host.log" "$WORK/$name-join$j.log" "$hc" "${codes[$((j - 1))]}" "$want")"
        [ -z "$out" ] || problems="$problems$([ "$players" -gt 2 ] && echo "[joiner $j] ")$out; "
    done
    local logs=("$WORK/$name-host.log") out
    for ((j = 1; j < players; j++)); do logs+=("$WORK/$name-join$j.log"); done
    problems="$problems$(link_run_problems "$link" "${logs[@]}")"
    if [ "$oracle" = yes ]; then
        out="$(oracle_problems "$WORK/$name-host.log.ticks")"
        [ -z "$out" ] || problems="${problems}against the oracle: $out; "
    fi
    [ -z "$delay" ] || problems="$problems$(delay_problems "$delay" "${logs[@]}")"
    if [ -n "$problems" ]; then fail "($name) $problems"; return 0; fi
    local summary; summary="$(compare_ticks "$WORK/$name-host.log.ticks" "$WORK/$name-join1.log.ticks")"
    echo "ok   ($name) $players processes: $summary, exit 0, result hash $(result_hash "$WORK/$name-host.log")$([ "$link" != none ] && echo ", over $link: $(damage_total "${logs[@]}") datagrams damaged")$([ "$oracle" = yes ] && echo ", the oracle's trail")"
}

pair "plain" "SUPERSONIC_NET_DELAY=2" "SUPERSONIC_NET_DELAY=2" equal 2 none yes 2
[ "$NOT_CHECKED" -eq 1 ] && { echo "tools/verify-net-udp.sh: NOT CHECKED, nothing ran: $NOT_RUN" >&2; exit 77; }
pair "lossy" "SUPERSONIC_NET_LINK=wifi" "SUPERSONIC_NET_LINK=wifi" equal 2 wifi no
pair "three" "SUPERSONIC_NET_DELAY=3" "SUPERSONIC_NET_DELAY=3" equal 3 none no 3
pair "control" "" "SUPERSONIC_NET_CORRUPT=0:150" firstdiff:150 2 none no

# A recorded peer replays. The host of a pair runs with --record; the same binary then replays its file with no network: no socket, no handshake, the file as its only input.
recorded_and_replayed() {
    local name="record" hpid jpid hc jc pc port="$WORK/record.port" file="$WORK/record.replay" out held
    rm -f "$port" "$file" "$WORK/$name-host.code"
    start "$name-host" "SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_PORT_FILE=$port" "${PEER_ARGS[@]}" --record "$file"; hpid=$START_PID
    if ! wait_port "$port" "$name-host"; then
        reap "$hpid"; hc="$(code_of "$name-host")"
        if [ "$hc" -eq 77 ]; then NOT_CHECKED=1; NOT_RUN="$NOT_RUN $name"; echo "NOT CHECKED ($name) - $(grep -m1 'NOT CHECKED' "$WORK/$name-host.log")"; return 0; fi
        fail "($name) the host never said where it listens (exit $hc): $(tail -n 3 "$WORK/$name-host.log" | tr '\n' ' ')"
        return 0
    fi
    start "$name-join" "SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=$(cat "$port")" "${PEER_ARGS[@]}"; jpid=$START_PID
    reap "$jpid"; jc="$(code_of "$name-join")"; reap "$hpid"; hc="$(code_of "$name-host")"
    if [ "$jc" -eq 77 ]; then NOT_CHECKED=1; NOT_RUN="$NOT_RUN $name"; echo "NOT CHECKED ($name) - $(grep -m1 'NOT CHECKED' "$WORK/$name-join.log")"; return 0; fi
    out="$(judge "$WORK/$name-host.log" "$WORK/$name-join.log" "$hc" "$jc" equal)"
    if [ -n "$out" ]; then fail "($name) the recorded pair: $out"; return 0; fi
    held="$(held_ticks "$file")"
    if [ "${held:-0}" -lt "$MIN" ]; then fail "($name) the recording holds '${held:-0}' ticks, fewer than $MIN"; return 0; fi
    start "$name-play" "SUPERSONIC_NET_ROLE=host" --scene assets/scenes/MainScene.scene --replay "$file"
    reap "$START_PID"; pc="$(code_of "$name-play")"
    out="$(replay_problems "$WORK/$name-host.log" "$WORK/$name-play.log" "$pc" "$held")"
    if [ -n "$out" ]; then fail "($name) $out: $(grep -m1 'fatal\|diverged\|stalled' "$WORK/$name-play.log")"; return 0; fi
    echo "ok   ($name) a peer's --record replays with no network: $held of $held ticks, the same hash at every one"
}
recorded_and_replayed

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

# A number that is not a number, or a port that is not one, is a usage error naming the variable, and the process opens nothing. (Run directly: it ends at once.)
usage_error() {   # usage_error <assignment> <variable it must name>
    local out code
    out="$(env "${UNSET[@]}" SUPERSONIC_NET_ROLE=host "$1" ${STOPPER[@]+"${STOPPER[@]}"} "$EXE" "${PEER_ARGS[@]}" 2>&1)"; code=$?
    if [ "$code" -eq 2 ] && printf '%s' "$out" | grep -q "$2 is a decimal number" && ! printf '%s' "$out" | grep -q 'listening on'; then echo "ok   (usage) $1: exit 2, names $2, opened nothing"
    else fail "(usage) $1: exit $code, $(printf '%s' "$out" | tail -n 2 | tr '\n' ' ')"; fi
}
usage_error "SUPERSONIC_NET_PORT=65536" SUPERSONIC_NET_PORT
usage_error "SUPERSONIC_NET_PORT=-1" SUPERSONIC_NET_PORT
usage_error "SUPERSONIC_NET_PORT=http" SUPERSONIC_NET_PORT
usage_error "SUPERSONIC_NET_PLAYERS=two" SUPERSONIC_NET_PLAYERS
usage_error "SUPERSONIC_NET_TIMEOUT_MS=1e3" SUPERSONIC_NET_TIMEOUT_MS
usage_error "SUPERSONIC_NET_DELAY=33" SUPERSONIC_NET_DELAY

# The variables of THIS script's environment are not passed on: a host started with a stale one of the caller's (here a port that is no port, which the program refuses at once if it sees it) must
# still listen, and it ends at its own bound when nobody joins.
SUPERSONIC_NET_PORT=99999 SUPERSONIC_NET_LINK=hostile start "scrub-host" "SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_TIMEOUT_MS=1000" "${PEER_ARGS[@]}"; spid=$START_PID
reap "$spid"
if grep -q 'listening on 127.0.0.1:' "$WORK/scrub-host.log" && ! grep -q 'SUPERSONIC_NET_PORT is' "$WORK/scrub-host.log" && ! grep -q 'LinkSimulator' "$WORK/scrub-host.log"; then
    echo "ok   (scrub) a stale SUPERSONIC_NET_PORT and SUPERSONIC_NET_LINK of the caller's shell reached no process"
else fail "(scrub) a process of this script read a variable of the caller's environment: $(head -n 3 "$WORK/scrub-host.log" | tr '\n' ' ')"; fi

if [ "$BROKEN" -ne 0 ]; then echo "tools/verify-net-udp.sh: a control is broken, so this run proves nothing." >&2; exit 1; fi
[ "$FAILED" -eq 0 ] || exit 1
# A pair that did not run is not a pair that agreed: the sentence below is for a run in which every pair did.
if [ "$NOT_CHECKED" -ne 0 ]; then echo "tools/verify-net-udp.sh: NOT CHECKED, these pairs did not run (no UDP socket for them here):$NOT_RUN. The pairs that did run agreed; this is not a pass." >&2; exit 77; fi
echo "tools/verify-net-udp.sh: every process pair agreed on every tick, the plain pair ran the oracle's trail, the lossy pair was carried and damaged by its link, the negative control differed at tick 150 and no more, and every control held."
exit 0

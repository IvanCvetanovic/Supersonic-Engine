#!/usr/bin/env python3
"""Writes README-round2.md, sweep-round2.jsonl and the round-2 patches of this folder from the evidence of S26's second round.

Inputs (the evidence folder of the cloud box; the files they were copied into are in this folder):
  EV/mut2/results.jsonl     the first run of the 83 mutants of mutants2.py (a01 to d40) on the tests of 9b9e31c
  EV/mut2f/results.jsonl    the re-run of the twelve that mattered (the eleven that lived, and b11) and the four e-series, on the tests of 46d0d59
  EV/mut2/sweep.jsonl       the first statement sweep (418 statements) on the sources of 9b9e31c
  EV/mut2c, mut2d, mut2e    (sweep.jsonl) the re-runs of the 32 that lived, on the tests of 46d0d59 (and one more case, below)
"""
import json
import os
import re
import shutil
import subprocess
import sys

EV = "/home/user/w5-evidence/S26"
REPO = "/home/user/w5c"
OUT = os.path.join(REPO, "docs/planning/2026-12-21-s26-mutants")
FIRST_REV = "9b9e31c"
sys.path.insert(0, OUT)
from mutants2 import MUTANTS  # noqa: E402


def git_show(rev, path):
    return subprocess.run(["git", "-C", REPO, "show", "%s:%s" % (rev, path)], capture_output=True, text=True).stdout


def load(path):
    return [json.loads(l) for l in open(path) if l.startswith("{")]


first = {r["id"]: r for r in load(os.path.join(EV, "mut2/results.jsonl"))}
final = dict(first)
rerun = {}
for r in load(os.path.join(EV, "mut2f/results.jsonl")):
    final[r["id"]] = r
    rerun[r["id"]] = r

TEXT = {}


def enclosing(test_file, line, rev):
    key = (test_file, rev)
    if key not in TEXT:
        TEXT[key] = (open(os.path.join(REPO, "tests", test_file), encoding="utf-8").read() if rev is None else git_show(rev, "tests/" + test_file)).split("\n")
    lines = TEXT[key]
    for i in range(line - 1, -1, -1):
        m = re.match(r"^(?:static )?void (test\w+)\(", lines[i])
        if m:
            return m.group(1)
    return "?"


def caught_by(r, rev):
    if r["verdict"] == "DOES-NOT-BUILD":
        return "does not build (the compiler)"
    if r["verdict"] == "ALIVE":
        return "ALIVE"
    k = r["killers"][0]
    first_line = k["first"][0] if k["first"] else ""
    m = re.search(r"(test_\w+\.cpp):(\d+)", first_line)
    if m:
        return "%s, `%s`" % (k["suite"], enclosing(m.group(1), int(m.group(2)), rev if m.group(1) == "test_netlink.cpp" else None))
    return "%s (exit %d, no assertion line)" % (k["suite"], k["exit"])


EQUIV = {
    "b04": "equivalent: a slot of 16 does not fit the four bits `WriteBits` is asked for, so the writer fails and the encoder answers false either way. The two guards are each redundant beside the other and "
           "needed together: `b11` deletes both and is killed.",
    "c08": "equivalent: the delay is `ceil((rtt / 2 + jitter + tick) / tick)`, which is at least 1 for any tick above 0 (the frame margin is itself a whole tick), and a tick of 0 answers the most before the "
           "clamp is reached, so the clamp's lower bound of 1 is never what decides.",
    "c13": "equivalent: with `t2 < t1` the held time `t2 - t1` wraps to a number near 2^64, which is more than any round trip (under 2^60) and is refused by the very next test, `held > trip`, and counted as "
           "refused by the same counter.",
}

ADDED = {
    "a04": "a leg of `testBelowAndChanceAreIntegerArithmetic`: for four seeds, the first draw's residue is a chance that is false and the residue plus one a chance that is true",
    "b09": "`testASyncPacketHasOneEncodingAndEveryDamageIsRefused` hands every refused decode a packet that is NOT empty and requires it empty afterwards, and a null and a too-long buffer likewise",
    "d05": "`testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` has a second table in which the session's own endpoint sends an input packet and a sync packet that name the local slot",
    "d14": "`testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime`: a refused tick holds the session at that tick, is offered again at every pump and nothing later is offered",
    "d15": "the same case: every refusal is counted, not the first only",
    "d23": "`testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing`",
    "d24": "`testOneEchoIsOneSampleHoweverOftenItIsRepeated`",
    "d33": "`testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting` (a transport that always has one more datagram)",
}

# ---- the sweep ------------------------------------------------------------------------------------------------------------------------------------------
sweep_first = load(os.path.join(EV, "mut2/sweep.jsonl"))
sweep_final = {(r["file"], r["line"]): dict(r, first=r["verdict"]) for r in sweep_first}
for d in ("mut2c", "mut2d", "mut2e"):
    p = os.path.join(EV, d, "sweep.jsonl")
    if os.path.exists(p):
        for r in load(p):
            key = (r["file"], r["line"])
            sweep_final[key]["verdict"] = r["verdict"]
            sweep_final[key]["rerun"] = d

SWEEP_NOTE = {
    ("LinkSimulator.cpp", 99): "test added: the hostile preset's MTU is 576 and every other's 0 (`testPresetsAreNamedAndPerfectIsTheDefault`)",
    ("LinkSimulator.cpp", 122): "test added: a full inbox is counted at the receiver and read through the simulator that wraps it (`testTheReceivePathIsTheInnerTransportsAndTheNoRouteCountIsToo`)",
    ("LinkSimulator.cpp", 218): "test added: a datagram that is due leaves when its sender's simulator is asked to Receive (same case)",
    ("SyncPacket.cpp", 23): "equivalent beside line 37 (the writer's own failure), and the two are held together by `b11`",
    ("SyncPacket.cpp", 37): "equivalent beside line 23 (see there)",
    ("SyncPacket.cpp", 43): "test added: `testASyncBodyIsDecodedOrRefusedOnItsOwn` (a refused body leaves nothing of the earlier packet)",
    ("SyncPacket.cpp", 44): "test added: the same case (a body too long for a datagram)",
    ("SyncPacket.cpp", 45): "test added: the same case (a body too short)",
    ("SyncPacket.cpp", 46): "test added: the same case (a null buffer that claims bytes)",
    ("NetClock.cpp", 75): "equivalent: the ring is zero at construction and after Reset, and with one sample the loop's lowest and highest are the same number, so the spread is 0 either way",
    ("NetClock.cpp", 86): "test added: without an estimate the two clocks are the identity, past the clock's range too (`testLocalAndRemoteTimeAreInverseAndClamped`)",
    ("NetClock.cpp", 91): "test added: the same case, the other direction",
    ("NetClock.cpp", 98): "equivalent: a place at or past the sample count is never read, so the old samples left in it change nothing (the index, line 99, is what Reset must restart)",
    ("NetClock.cpp", 99): "test added: a window that restarted where the last one stopped read the jitter from the wrong places (`testTheEstimateIsTheSampleWithTheLeastRoundTrip`, after Reset)",
    ("LockstepSession.cpp", 44): "equivalent: the loop that follows ends on the same condition and the message is the same",
    ("LockstepSession.cpp", 49): "test added: an inert session's Flush, Complete and NeedsLocal touch no ring (there is none) and a delay of four billion ticks is refused, not built (`testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy`)",
    ("LockstepSession.cpp", 67): "test added: silence is counted from the session's own start and not from the clock's origin (`testASilentPeerIsReportedAndNeverReplacedByAnInput`)",
    ("LockstepSession.cpp", 68): "equivalent: the first sync is sent whatever the ack, and it writes the ack it sent over this value before anything reads it (the behaviour is held anyway: `testASessionThatStartsLateAsksForNoAckBeforeSomethingAdvances`)",
    ("LockstepSession.cpp", 88): "test added: an inert session is never complete (same case as 49)",
    ("LockstepSession.cpp", 90): "equivalent: no slot holds a tick 256 or more past the floor (a peer's tick that far ahead is refused as ahead, and the local stream is shorter than the ring and starts at or below the floor)",
    ("LockstepSession.cpp", 118): "test added: an inert session's pump takes nothing and sends nothing (same case)",
    ("LockstepSession.cpp", 212): "equivalent: the pump trims the local stream at the end of `compose`, and a sync packet is only handled inside a pump",
    ("LockstepSession.cpp", 263): "test added: `testTheStreamIsTrimmedWhenTheRunCatchesUpToAnAckAlreadyHeld`",
    ("LockstepSession.cpp", 281): "unreachable: the oldest-gap window is cut from its newest end only while more than one tick is left, and one tick always fits a datagram (`testAWindowTooBigForADatagramIsCutAndTheRestStillGoesOut` sends the largest payload)",
    ("LockstepSession.cpp", 282): "test added: `testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted`",
    ("LockstepSession.cpp", 285): "unreachable: the callers never hand over an empty range (the newest window holds at least the newest tick, the gap at least the tick the peer needs), and a range of one fits",
    ("LockstepSession.cpp", 286): "unreachable (same)",
    ("LockstepSession.cpp", 336): "test added: the resend interval counts from the last send, from a clock that is not at its origin (`testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked`)",
    ("LockstepSession.cpp", 344): "test added: both packets of a send are counted (same case, and `testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted`)",
    ("LockstepSession.cpp", 346): "test added: the gap is repeated at the resend interval and not before (the second case)",
    ("LockstepSession.cpp", 372): "equivalent: the not-stalled branch of the same function zeroes the frame count, so an episode starts from 0 either way",
    ("LockstepSession.cpp", 379): "test added: the longest stall includes the one that is going on (`testAStallIsReportedWithWhoIsMissingAndForHowLong`)",
}

first_alive = [(k, v) for k, v in sweep_final.items() if v["first"] == "alive"]
assert len(first_alive) == 32, len(first_alive)
for (f, l), v in first_alive:
    assert (os.path.basename(f), l) in SWEEP_NOTE, (f, l)

with open(os.path.join(OUT, "sweep-round2.jsonl"), "w") as f:
    for key in sorted(sweep_final):
        v = sweep_final[key]
        f.write(json.dumps({"file": v["file"], "line": v["line"], "text": v["text"], "first": v["first"], "final": v["verdict"]}) + "\n")

n = len(sweep_final)
killed_final = sum(1 for v in sweep_final.values() if v["verdict"].startswith("killed"))
nobuild = sum(1 for v in sweep_final.values() if v["verdict"] == "does-not-build")
alive_final = sum(1 for v in sweep_final.values() if v["verdict"] == "alive")
per_file = {}
for (fl, l), v in sweep_final.items():
    b = os.path.basename(fl)
    d = per_file.setdefault(b, [0, 0, 0, 0])
    d[0] += 1
    d[1] += v["verdict"].startswith("killed")
    d[2] += v["verdict"] == "does-not-build"
    d[3] += v["verdict"] == "alive"
assert killed_final + nobuild + alive_final == n

# ---- patches -------------------------------------------------------------------------------------------------------------------------------------------
os.makedirs(os.path.join(OUT, "patches"), exist_ok=True)
for m in MUTANTS:
    for d in ("mut2f", "mut2"):
        src = os.path.join(EV, d, "patches", m["id"] + ".patch")
        if os.path.exists(src):
            shutil.copy(src, os.path.join(OUT, "patches", m["id"] + ".patch"))
            break
    else:
        raise SystemExit("no patch for " + m["id"])

# ---- the README ---------------------------------------------------------------------------------------------------------------------------------------
lines = []
w = lines.append


def cell(s):
    return s.replace("|", "/")


w("# S26 round 2 (steps 3 and 4): the mutation pass and the statement sweep")
w("")
w("Wave 5, lane C, 22 December 2026, on the commits `9b418f3` (step 3, `LinkSimulator`) and `9b9e31c` (step 4, `NetClock`, `SyncPacket`, `LockstepSession`). Round 1's pass is `README.md`, in this folder; this is round 2's and is")
w("kept apart because `make_readme.py` regenerates that file whole. Every mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin")
w("and the headless program off), built and run against `test_netlink` (and, for the four `e` mutants, `test_netwire`), with the same limits as round 1 (4 GiB of address space, 60 s of CPU, a bounded output file).")
w("`patches/<id>.patch` is each mutant as `git diff`. The harness is `mutate.py` and `sweep.py` (they read `S26_MUTANTS=mutants2`, `S26_SWEEP_SUITES` and `S26_MUT_OUT`), the list is `mutants2.py` and this file is written by `make_readme2.py`.")
w("**A mutant a suite cannot kill is a finding, and the answer is a test or a written reason: never a mutant dropped.**")
w("")
w("## The first run, and what it left alive")
w("")
nfirst = sum(1 for r in first.values() if r["verdict"] == "KILLED")
w("83 mutants (`a01` to `d40`) on the tests of `9b9e31c`: **%d killed, %d alive**. The eleven that lived, and what was done about each (the tests are `46d0d59`'s: eight were killed by the re-run and three are argued equivalent; `b11` is the one new mutant the re-run added):" % (nfirst, sum(1 for r in first.values() if r["verdict"] == "ALIVE")))
w("")
w("| Id | What it breaks | What was done | Now |")
w("|---|---|---|---|")
for m in MUTANTS:
    r0 = first.get(m["id"])
    if r0 is None or r0["verdict"] != "ALIVE":
        continue
    r1 = rerun[m["id"]]
    act = EQUIV.get(m["id"]) or ("test added: " + ADDED[m["id"]])
    now = "ALIVE (argued equivalent)" if r1["verdict"] == "ALIVE" else "killed: " + caught_by(r1, None)
    w("| %s | %s | %s | %s |" % (m["id"], cell(m["name"]), cell(act), cell(now)))
w("")
w("`b11` is not one of the 83: deleting the slot's range check AND the writer's failure check together (each is redundant beside the other, `b04`) is killed by `testASyncPacketCannotBeMadeOfWhatItCannotSay`'s slot-16 leg, which shows the two guards are not both dead.")
w("")
w("## The mutants (%d)" % len(MUTANTS))
w("")
verdict_counts = {}
for m in MUTANTS:
    r = final[m["id"]]
    v = r["verdict"]
    if m["id"] in EQUIV:
        v = "EQUIVALENT"
    verdict_counts[v] = verdict_counts.get(v, 0) + 1
w("%d killed by a suite, %d alive and argued equivalent (above), %d did not build. `a` is the link and its generator, `b` the sync packet's codec, `c` the clock, `d` the lockstep session, `e` the no-clock scan." % (
    verdict_counts.get("KILLED", 0), verdict_counts.get("EQUIVALENT", 0), verdict_counts.get("DOES-NOT-BUILD", 0)))
w("A row's \"Caught by\" is the first assertion that failed, resolved to its case in the file the run saw: `9b9e31c`'s for a mutant that was not re-run, `46d0d59`'s (the final tests) for the twelve that were and for `e01` to `e04`.")
w("")
w("| Id | File | What it breaks | Caught by |")
w("|---|---|---|---|")
for m in sorted(MUTANTS, key=lambda x: x["id"]):
    r = final[m["id"]]
    if m["id"] in EQUIV:
        c = "ALIVE: " + EQUIV[m["id"]]
        if r["verdict"] != "ALIVE":
            raise SystemExit(m["id"] + " is argued equivalent and was killed")
    else:
        c = caught_by(r, None if m["id"] in rerun else FIRST_REV)
        if r["verdict"] == "ALIVE":
            raise SystemExit(m["id"] + " is alive and has no reason")
    w("| %s | `%s` | %s | %s |" % (m["id"], os.path.basename(m["file"]), cell(m["name"]), cell(c)))
w("")
w("## The statement sweep")
w("")
w("One statement (one line ending in `;`) deleted at a time from the four files of round 2's pure functions, whose bits a pinned stream, a packet or a composed tick depend on: all of `LinkSimulator.cpp` (the generator, the pipeline, the presets),")
w("`SyncPacket.cpp`, `NetClock.cpp` and `LockstepSession.cpp`, on the sources of `9b9e31c` and the tests of that commit for the first pass, then the tests of `46d0d59` for the 32 that lived.")
w("")
w("%d statements: **%d killed by a suite, %d do not build** (a deleted declaration, a deleted `return` of a function that returns a value: the compiler refuses them), **%d alive** after the second pass, each argued below. The first pass left 32 alive." % (n, killed_final, nobuild, alive_final))
w("")
w("| File | Statements | Killed | Do not build | Alive |")
w("|---|---|---|---|---|")
for b in ("LinkSimulator.cpp", "SyncPacket.cpp", "NetClock.cpp", "LockstepSession.cpp"):
    d = per_file[b]
    w("| `%s` | %d | %d | %d | %d |" % (b, d[0], d[1], d[2], d[3]))
w("")
w("The 32 the first pass left alive (the line numbers are those of `9b9e31c`):")
w("")
w("| Statement | File and line | What was done | Now |")
w("|---|---|---|---|")
for (f, l), v in sorted(first_alive, key=lambda kv: (os.path.basename(kv[0][0]), kv[0][1])):
    b = os.path.basename(f)
    now = "killed" if v["verdict"].startswith("killed") else "alive (argued)"
    w("| `%s` | `%s:%d` | %s | %s |" % (v["text"].replace("|", "/"), b, l, cell(SWEEP_NOTE[(b, l)]), now))
w("")
w("Everything else was killed by a suite or does not build: the full list, with each statement's first and final verdict, is `sweep-round2.jsonl` in this folder, and `sweep.py` reproduces it.")
w("")
w("## What this does not hold")
w("")
w("- The mutants were run with GCC 13.3 in Release, against `test_netlink` alone (and `test_netwire` for the `e` series): the wire of kind 1 is untouched by round 2 and is round 1's. A mutant that is undefined behaviour might be silent under another compiler; the suite's own bounds cases are what hold that.")
w("- The first run's 71 kills that were not re-run were run against `9b9e31c`'s tests. `46d0d59` only ADDS cases and checks (three statements of an old case were changed to pre-fill a buffer: `git diff 9b9e31c 46d0d59 -- tests/test_netlink.cpp`), so a kill there is a kill now; the table says which file each line is resolved against.")
w("- Nothing here runs a socket, a handshake or a second process: round 3's. The session is held by a `VirtualTime` and the loopback network, and the pacer by `testTheSimulationNeverAdvancesWithoutEveryPlayersInputOnEveryPreset` on the real `TickPacer`.")
w("- The sweep deletes statements; it does not reorder or duplicate them. The mutants carry the orderings (`a07`, `a14`, `d08`, `d09`, `d10`).")
w("")
open(os.path.join(OUT, "README-round2.md"), "w").write("\n".join(lines))
print("mutants", len(MUTANTS), verdict_counts, "sweep", n, killed_final, nobuild, alive_final)

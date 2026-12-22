#!/usr/bin/env python3
"""Writes README-round3.md of this folder: round 3's mutants (mutants4.py) and the sweep of the new code, and what caught each.

Inputs (the evidence folder of the cloud box): EV/mut4/results.jsonl (the first run, against the tests of b6de9f6), EV/mut4b/results.jsonl (the mutants that did not build or lived, again, against the tests of the
commit below), EV/mut4s/sweep.jsonl (the statement sweep) and the patches of both runs. `python3 make_readme_round3.py <tests commit>` writes the README and copies the patches.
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
sys.path.insert(0, OUT)
from mutants4 import MUTANTS  # noqa: E402

FIRST_COMMIT = "b6de9f6"
SECOND_COMMIT = sys.argv[1] if len(sys.argv) > 1 else "HEAD"
NAMED = {
    "u83": "`testARunWhoseAcksAreSlowRefusesALocalPushAndTakesItAgainAndNeverDeadlocks` (through `checkRun`: \"a perfect link with acks ten seconds apart: every peer ran 700 ticks within the limit\")",
    "u87": "`checkRun`, in every case that calls it (\"peer 0's trail begins at the agreed start tick 0\": 32 failures)",
}
ARGUED = {
    "u84": "ALIVE, argued equivalent: the glue's per-frame top-up (after the Pump) pushes everything the per-tick top-up would, a tick later at most; what the peers compute is a function of the payloads of each tick, and every hash comparison is the same. It is a latency property (a frame of several ticks has its later pushes at the frame's end).",
    "u85": "ALIVE, argued equivalent: a push that is not flushed goes out in the next Pump (the driver's top-of-frame pump, a few hundred microseconds later in the real run): a latency property, invisible to a hash of the world.",
}


def load(path):
    return [json.loads(l) for l in open(path) if l.startswith("{")] if os.path.exists(path) else []


def source(commit, path):
    return subprocess.run(["git", "-C", REPO, "show", f"{commit}:{path}"], capture_output=True, text=True).stdout.split("\n")


def enclosing(lines, line):
    for i in range(line - 1, -1, -1):
        m = re.match(r"^(?:static )?void (test\w+)\(", lines[i])
        if m:
            return m.group(1)
    return "?"


first = {r["id"]: r for r in load(os.path.join(EV, "mut4/results.jsonl"))}
again = {r["id"]: r for r in load(os.path.join(EV, "mut4b/results.jsonl"))}
cache = {}


def tests_at(commit, suite):
    key = (commit, suite)
    if key not in cache:
        cache[key] = source(commit, f"tests/{suite}.cpp")
    return cache[key]


def describe(rec, commit):
    if rec["verdict"] == "KILLED":
        k = rec["killers"][0]
        for f in k["first"]:
            m = re.search(r"(test_\w+)\.cpp:(\d+)", f)
            if m:
                return f"killed: {m.group(1)}, `{enclosing(tests_at(commit, m.group(1)), int(m.group(2)))}`"
        tail = k.get("tail", "")
        return f"killed: {k['suite']} ({'crashed' if k['exit'] < 0 else 'exit ' + str(k['exit'])}: {tail.strip()[:60]})"
    return rec["verdict"]


rows = []
counts = {"killed": 0, "alive-argued": 0, "alive": 0, "no-build": 0}
os.makedirs(os.path.join(OUT, "patches"), exist_ok=True)
for m in MUTANTS:
    i = m["id"]
    rec, commit = first.get(i), FIRST_COMMIT
    note = ""
    if i in again:
        if rec is not None and rec["verdict"] != "KILLED":
            note = {"DOES-NOT-BUILD": "did not build in the first run (a warning that is an error): rewritten; ", "ALIVE": "ALIVE in the first run: a case was added; "}.get(rec["verdict"], "")
        rec, commit = again[i], SECOND_COMMIT
    if rec is None:
        continue
    if rec["verdict"] == "KILLED":
        counts["killed"] += 1
        verdict = note + describe(rec, commit)
    elif rec["verdict"] == "ALIVE" and i in ARGUED:
        counts["alive-argued"] += 1
        verdict = ARGUED[i]
    elif rec["verdict"] == "ALIVE":
        counts["alive"] += 1
        verdict = "ALIVE (no argument written: a finding)"
    else:
        counts["no-build"] += 1
        verdict = rec["verdict"]
    # A failing check inside a helper (not a `void test...` function) has no case to name: the review pass of round 3 ran u83 and u87 again and read the failing messages.
    verdict = verdict.replace("`?`", NAMED.get(i, "`?`"))
    rows.append((i, os.path.basename(m["file"]), m["name"], verdict))
    for base in ("mut4b", "mut4"):
        p = os.path.join(EV, base, "patches", f"{i}.patch")
        if os.path.exists(p):
            shutil.copy(p, os.path.join(OUT, "patches", f"{i}.patch"))
            break

final = {}
for base in ("mut4s", "mut4s2", "mut4s3"):   # the first sweep, the alive statements again after the cases it asked for, and the last four
    for r in load(os.path.join(EV, base, "sweep.jsonl")):
        final[(r["file"], r["line"])] = dict(r, run=base)

ALIVE_WHY = {
    ("ReliableChannel.cpp", 106): "redundant: both callers initialise `count` to 0 before the call",
    ("ReliableChannel.cpp", 107): "a guard no caller can trip: `Pump` calls `sendFrom` only with `m_sentUpTo < m_nextSeq` (and not below the base: `onAck` keeps it up) or with the base of a non-empty queue",
    ("ReliableChannel.cpp", 142): "the timeout check that follows sets nothing new for a dead channel and returns: the same observable behaviour",
    ("ReliableChannel.cpp", 157): "redundant for a resend interval above 0: the unsent loop has just set the last send to now, so the resend branch is not due, and the ack was cleared the line before",
    ("ReliableChannel.cpp", 168): "redundant for a resend interval above 0 for the same reason",
    ("Handshake.cpp", 67): "the last case of a switch: the break is the end of it",
    ("Handshake.cpp", 69): "unreachable: a handshake message is under 100 bytes and the writer's cap is 255",
    ("Handshake.cpp", 76): "redundant: BitReader treats a null buffer as empty, and a message over 255 bytes cannot be one encoding (bytes are left over)",
    ("Handshake.cpp", 123): "the last case of a switch",
    ("Handshake.cpp", 241): "the last case of a switch",
    ("Handshake.cpp", 276): "redundant with the member's own initialiser",
    ("Handshake.cpp", 277): "redundant: the slot's default is 0",
    ("Handshake.cpp", 286): "redundant: the offset's default is 0",
    ("Handshake.cpp", 306): "a state that is not Running has nothing left to decide: the checks after it only move a Running handshake",
    ("Handshake.cpp", 312): "the loop ends with the state Failed either way",
    ("Handshake.cpp", 364): "redundant: a repeat of the Pong is also refused by `m_reported` and by the t0 that no longer matches the ping that is out",
    ("Handshake.cpp", 406): "the end of a case",
    ("Handshake.cpp", 414): "a Failed joiner that is stepped again sends only acknowledgments and decides nothing",
    ("Handshake.cpp", 420): "redundant: a message's default type is Hello",
    ("Handshake.cpp", 429): "a state that is not Running has nothing left to decide",
    ("UdpTransport.cpp", 93): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 103): "`SocketRuntime` cannot fail where there is nothing to start (every platform but Windows)",
    ("UdpTransport.cpp", 106): "`socket()` fails only without permission or descriptors, which no case can make this box do; the `bind` failures beside it (an address in use, an address that is not this machine's) are held",
    ("UdpTransport.cpp", 114): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 115): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 116): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 117): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 166): "inside `#if defined(_WIN32)`: not compiled here (L9)",
    ("UdpTransport.cpp", 139): "a closed transport: the transport is closed only by its destructor, so no call can reach it",
    ("UdpTransport.cpp", 140): "the same",
    ("UdpTransport.cpp", 143): "Linux accepts an address family of 0 on a UDP `sendto`; Windows does not (L9)",
    ("UdpTransport.cpp", 144): "every send in the suite is to 127.0.0.1 and an address of 0.0.0.0 reaches this machine too: the destination HOST is held by L11 (two machines)",
    ("UdpTransport.cpp", 160): "a closed transport (see 139)",
    ("UdpTransport.cpp", 176): "the Windows-only branch of a datagram larger than the buffer (`WSAEMSGSIZE`): POSIX truncates silently and the buffer is one byte over the limit",
    ("UdpTransport.cpp", 177): "the same",
    ("UdpTransport.cpp", 179): "an operating-system error that is not 'nothing there' or a reset, which no test can make the system produce",
    ("UdpTransport.cpp", 180): "the same",
    ("UdpTransport.cpp", 181): "the same",
}
sc = {}
alive = []
for (f, line), r in sorted(final.items()):
    base = os.path.basename(f)
    v = r["verdict"].split(":")[0]
    sc.setdefault(base, {}).setdefault(v, 0)
    sc[base][v] += 1
    if v == "alive":
        alive.append((base, line, r["text"], ALIVE_WHY.get((base, line))))

with open(os.path.join(OUT, "README-round3.md"), "w", encoding="utf-8") as f:
    f.write("# S26 round 3: the mutants of the UDP transport, the wall clock, the reliable packet and channel, the demultiplexer, the handshake and the proof's glue\n\n")
    f.write("Wave 5, lane C, 22 December 2026. The harness is `mutate.py` (`S26_MUTANTS=mutants4`), the list is `mutants4.py`, each mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`,\n")
    f.write("a Release tree with the editor, the plugin and the headless program off) and `patches/u01.patch` to `patches/u87.patch` are the mutants as `git diff`. `make_readme_round3.py` writes this file from the run's results.\n\n")
    f.write(f"The first run was against the tests of `{FIRST_COMMIT}`; the mutants that did not build (a warning that is an error under `SUPERSONIC_WERROR`, so the first text had to be written so that it still builds) or that lived were run again after\nthe cases they asked for were added (`{SECOND_COMMIT[:7]}`). The statement sweep ran against the same tests (`4758df1`) and its alive statements again after the cases it asked for (`01490a5`, then `ce39abb` for the last four).\n\n")
    f.write("| Id | File | What it breaks | Caught by |\n|---|---|---|---|\n")
    for i, fn, name, verdict in rows:
        f.write(f"| {i} | `{fn}` | {name} | {verdict} |\n")
    f.write(f"\n{len(rows)} mutants: {counts['killed']} killed, {counts['alive-argued']} alive and argued equivalent, {counts['alive']} alive without an argument, {counts['no-build']} that do not build.\n\n")
    f.write("## The statement sweep of the new code\n\n")
    f.write("`sweep.py` deletes one statement at a time from a file (`S26_SWEEP_SUITES=test_netsock`), rebuilds and runs the suite: killed, alive, or does not build (a deleted declaration or a now-unused value is a compile error under `-Werror`). The first sweep read every statement of `ReliablePacket.cpp`, `ReliableChannel.cpp`, `Handshake.cpp`, `TransportDemux.cpp` and the second half of `UdpTransport.cpp` (504 statements); 83 statements were alive at first; the alive ones got the cases named in `01490a5` and `ce39abb` and were swept again (a later sweep replaces an earlier verdict for the same statement).\n\n")
    f.write("| File | killed | alive | does not build |\n|---|---|---|---|\n")
    for fn, c in sorted(sc.items()):
        f.write(f"| `{fn}` | {c.get('killed', 0)} | {c.get('alive', 0)} | {c.get('does-not-build', 0)} |\n")
    f.write("\n### What is still alive, and why it may be\n\n| File | Line | Statement | Why |\n|---|---|---|---|\n")
    for base, line, text, why in alive:
        f.write(f"| `{base}` | {line} | `{text[:90].replace('|', '/')}` | {why or 'NO ARGUMENT WRITTEN: a finding'} |\n")
    f.write("\nThe `UdpTransport.cpp` statements under `#if defined(_WIN32)` (WSACleanup, WSAIoctl and the Windows error mapping) are not compiled on this box, so no sweep of them is possible here: they are L9's.\n")
print(counts, len(rows), len(alive), "alive statements,", sum(1 for a in alive if not a[3]), "without an argument")

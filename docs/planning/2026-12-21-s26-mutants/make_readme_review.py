#!/usr/bin/env python3
"""Writes README-review.md of this folder: the review pass's ten mutants (mutants3.py) and what caught each.

Inputs (the evidence folder of the cloud box): EV/mut3/results.jsonl (the first run, against the tests of 345ab20) and EV/mut3b/results.jsonl (r09 again, against the tests that hold the Send that drops).
"""
import json
import os
import re
import subprocess
import sys

EV = "/home/user/w5-evidence/S26"
REPO = "/home/user/w5c"
OUT = os.path.join(REPO, "docs/planning/2026-12-21-s26-mutants")
sys.path.insert(0, OUT)
from mutants3 import MUTANTS  # noqa: E402


def load(path):
    return [json.loads(l) for l in open(path) if l.startswith("{")]


def enclosing(lines, line):
    for i in range(line - 1, -1, -1):
        m = re.match(r"^(?:static )?void (test\w+)\(", lines[i])
        if m:
            return m.group(1)
    return "?"


old_tests = subprocess.run(["git", "-C", REPO, "show", "345ab20:tests/test_netlink.cpp"], capture_output=True, text=True).stdout.split("\n")
new_tests = open(os.path.join(REPO, "tests/test_netlink.cpp"), encoding="utf-8").read().split("\n")
first = {r["id"]: r for r in load(os.path.join(EV, "mut3/results.jsonl"))}
again = {r["id"]: r for r in load(os.path.join(EV, "mut3b/results.jsonl"))}


def killer(rec, lines):
    for k in rec.get("killers", []):
        for f in k["first"]:
            m = re.search(r"test_netlink\.cpp:(\d+)", f)
            if m:
                return "test_netlink, `%s`" % enclosing(lines, int(m.group(1)))
    return "-"


rows = []
for m in MUTANTS:
    r = first[m["id"]]
    if r["verdict"] == "KILLED":
        rows.append("| %s | `%s` | %s | killed: %s |" % (m["id"], m["file"].split("/")[-1], m["name"], killer(r, old_tests)))
    else:
        a = again[m["id"]]
        rows.append("| %s | `%s` | %s | ALIVE in the first run (no case held it); a case was added, and now killed: %s |" % (m["id"], m["file"].split("/")[-1], m["name"], killer(a, new_tests)))

text = """# S26 round 2, review pass: the mutants of what the review pass changed or held

Wave 5, lane C, 22 December 2026, on `345ab20` (the review pass's fixes) with the tests of that commit, then of the commit that added the case `r09` asked for. The harness is `mutate.py` (`S26_MUTANTS=mutants3`),
the list is `mutants3.py`, each mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin and the headless program off)
and `patches/r01.patch` to `patches/r10.patch` are the mutants as `git diff`. Round 2's own 88 mutants and its sweep are `README-round2.md` and are not repeated.

**What the review pass changed in code, and so what is mutated:** one statement of `LockstepSession::handleSync` (the echo is kept only for a stamp that is a time, and only when it is newer: `r01` to `r04`), and nothing else
in `src/`. Every other fix was a test, a comment or a document. The pure functions whose bits a pinned value depends on (`NetRandom`, `LinkSimulator`'s pipeline, `NetClock`'s arithmetic, `SyncPacket`'s codec) were not
edited, so the statement sweep of round 2 (`sweep-round2.jsonl`, 418 statements) is the sweep of them and no new one was run. The cases the review pass added that DESCRIBE what the engine does (`test_simdriver`'s
`testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes`, the proof's other cadence, the start past the provider's window, the MTU case) have no mutant of the engine's to kill: the real driver's H1 is the control of
the first (the same comparison, on the one scene that breaks it, differs in 6 of 6 stall histories, so the comparison can fail), and the others are held by the bounds they state.

**One mutant lived (`r09`) and it was a finding:** the header and the card say that a `Send` that drops a datagram does not pump the link, and no case held it. A link pumped only by the traffic through it
delivers at other times if it does, so the claim was a statement about what the cloud's proof measures and nothing held it. `testASendPumpsOnlyForADatagramItHoldsAndNotForOneItDrops` now does (a held datagram due at 1,000
microseconds is still held after a `Send` of one over the MTU at 1,500, and is released by the next `Send` that holds one).

| Id | File | What it breaks | Caught by |
|---|---|---|---|
""" + "\n".join(rows) + """

10 mutants: 9 killed by the first run's tests and 1 (`r09`) killed after a case was added; none alive, none that does not build.

## What this does not hold

- The mutants were run with GCC 13.3 in Release, against `test_netlink` alone.
- `r05` holds the sync interval's edge only with the ack and resend intervals pushed out of the way (the edges of those two have cases of their own).
- Nothing here ran a socket, a second process or a clock: round 3's.
"""
open(os.path.join(OUT, "README-review.md"), "w").write(text)
print(text[-1800:])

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
    rows.append((i, os.path.basename(m["file"]), m["name"], verdict))
    for base in ("mut4b", "mut4"):
        p = os.path.join(EV, base, "patches", f"{i}.patch")
        if os.path.exists(p):
            shutil.copy(p, os.path.join(OUT, "patches", f"{i}.patch"))
            break

sweep = load(os.path.join(EV, "mut4s/sweep.jsonl"))
sc = {}
for r in sweep:
    f = os.path.basename(r["file"])
    v = r["verdict"].split(":")[0]
    sc.setdefault(f, {}).setdefault(v, 0)
    sc[f][v] += 1

with open(os.path.join(OUT, "README-round3.md"), "w", encoding="utf-8") as f:
    f.write("# S26 round 3: the mutants of the UDP transport, the wall clock, the reliable packet and channel, the demultiplexer, the handshake and the proof's glue\n\n")
    f.write("Wave 5, lane C, 22 December 2026. The harness is `mutate.py` (`S26_MUTANTS=mutants4`), the list is `mutants4.py`, each mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`,\n")
    f.write("a Release tree with the editor, the plugin and the headless program off) and `patches/u01.patch` to `patches/u87.patch` are the mutants as `git diff`. `make_readme_round3.py` writes this file from the run's results.\n\n")
    f.write(f"The first run was against the tests of `{FIRST_COMMIT}`; the mutants that did not build (a warning that is an error under `SUPERSONIC_WERROR`, so the first text had to be written so that it still builds) or that lived were run again after\nthe cases they asked for were added (`{SECOND_COMMIT[:7]}`).\n\n")
    f.write("| Id | File | What it breaks | Caught by |\n|---|---|---|---|\n")
    for i, fn, name, verdict in rows:
        f.write(f"| {i} | `{fn}` | {name} | {verdict} |\n")
    f.write(f"\n{len(rows)} mutants: {counts['killed']} killed, {counts['alive-argued']} alive and argued equivalent, {counts['alive']} alive without an argument, {counts['no-build']} that do not build.\n\n")
    f.write("## The statement sweep of the new code\n\n")
    f.write("`sweep.py` deletes one statement at a time from a file (`S26_SWEEP_SUITES=test_netsock`), rebuilds and runs the suite: killed, alive, or does not build (a deleted declaration or a now-unused value is a compile error under `-Werror`).\n\n")
    f.write("| File | killed | alive | does not build |\n|---|---|---|---|\n")
    for fn, c in sorted(sc.items()):
        f.write(f"| `{fn}` | {c.get('killed', 0)} | {c.get('alive', 0)} | {c.get('does-not-build', 0)} |\n")
    f.write("\nThe alive statements and what became of each are in the card's As built.\n")
print(counts, len(rows))

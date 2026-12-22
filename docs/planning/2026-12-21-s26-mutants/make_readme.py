#!/usr/bin/env python3
"""Writes docs/planning/2026-12-21-s26-mutants/README.md from results.jsonl, sweep.jsonl, the alive-round-1 list and the final test files."""
import json
import os
import re
import shutil
import sys

EV = "/home/user/w5-evidence/S26/mut"
REPO = "/home/user/w5c"
OUT = os.path.join(REPO, "docs/planning/2026-12-21-s26-mutants")
sys.path.insert(0, EV)
from mutants import MUTANTS  # noqa: E402

results = {}
for l in open(os.path.join(EV, "results.jsonl")):
    r = json.loads(l)
    results[r["id"]] = r


import subprocess

# The review pass re-ran these on the tests of commit 48453cc (before the two checks that its mutation pass asked for); w02, w17 and w21 to w24 were run on the tests as they are now.
# A line number in a result means a line of the file the run saw, so each is resolved against that file; every mutant NOT re-run keeps the cell round 1 wrote, because round 1's lines are
# round 1's files' (resolving them against today's files named the wrong test for a dozen of them).
RERUN = {"p%02d" % i for i in range(11, 23)} | {"s%02d" % i for i in range(1, 7)} | {"w%02d" % i for i in range(1, 25)}
RERUN_ON_CURRENT = {"w02", "w17", "w21", "w22", "w23", "w24"}
OLD_REV = "48453cc"


def git_show(rev, path):
    return subprocess.run(["git", "-C", REPO, "show", "%s:%s" % (rev, path)], capture_output=True, text=True).stdout


OLD_CELLS = {}
for row in git_show(OLD_REV, "docs/planning/2026-12-21-s26-mutants/README.md").split("\n"):
    m = re.match(r"^\| (\w+) \| `[^`]*` \| .*? \| (.*) \|$", row)
    if m:
        OLD_CELLS[m.group(1)] = m.group(2)

CURRENT_ID = None


def enclosing(test_file, line):
    if CURRENT_ID in RERUN_ON_CURRENT:
        text = open(os.path.join(REPO, "tests", test_file), encoding="utf-8").read()
    else:
        text = git_show(OLD_REV, "tests/" + test_file)
    lines = text.split("\n")
    for i in range(line - 1, -1, -1):
        m = re.match(r"^(?:static )?void (test\w+)\(", lines[i])
        if m:
            return m.group(1)
    return "?"


def caught_by(r):
    if r["verdict"] == "DOES-NOT-BUILD":
        return "does not build (the compiler)"
    if r["verdict"] == "ALIVE":
        return "ALIVE"
    k = r["killers"][0]
    first = k["first"][0] if k["first"] else ""
    m = re.search(r"(test_\w+\.cpp):(\d+)", first)
    if m:
        return "%s, `%s`" % (k["suite"], enclosing(m.group(1), int(m.group(2))))
    if k["exit"] < 0:
        return "%s (killed by a crash, signal %d, in the mutated world, with no assertion line before it: a kill, and a poor message)" % (k["suite"], -k["exit"])
    return "%s (exit %d, no assertion line)" % (k["suite"], k["exit"])


os.makedirs(os.path.join(OUT, "patches"), exist_ok=True)
for m in MUTANTS:
    src = os.path.join(EV, "patches", m["id"] + ".patch")
    if os.path.exists(src):
        shutil.copy(src, os.path.join(OUT, "patches", m["id"] + ".patch"))
for f in ("mutate.py", "mutants.py", "sweep.py", "make_readme.py"):
    shutil.copy(os.path.join(EV, f), os.path.join(OUT, f))

EQUIV = {
    "h05": "equivalent: the key is overwritten by the next first claim (`g_liveClaims == 0` takes the first-claimant branch), so clearing it when the last claim goes is hygiene that nothing reads",
    "n32": "equivalent: `WriteBits(payload.size(), 8)` refuses a 256-byte payload by its own fit check one statement later, so the encoder answers false either way (the explicit check is the documented refusal)",
    "n33": "equivalent: `WriteBits(slot, 4)` refuses a slot of 16 or more by its own fit check, so the encoder answers false either way",
    "p20": "equivalent since the review pass: the first statement of `BeginTick` (`AdvanceFloor(runTick)`) has already taken the window's start to `UINT64_MAX`, and `max` keeps it there when `runTick + 1` wraps to 0; the saturating form is kept for a reader and for an edit that reorders the two",
}

lines = []
w = lines.append
w("# S26 round 1: the mutation pass and the statement sweep (and the review pass after it)")
w("")
w("Round 2 (steps 3 and 4: the link simulator, the clock, the sync packet and the lockstep session) is in [README-round2.md](README-round2.md): 88 mutants and a 418-statement sweep.")
w("")
w("Wave 5, lane C, 21 December 2026, on the tip of `wave5/c` after `41652fc` (the guard) with the tests of the closing commit. Every mutant below is ONE textual change to ONE file of a scratch worktree")
w("(`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor off), built, and run against the three suites that can see the file: `test_netwire` for `core/net`, `test_replay` and `test_simdriver`")
w("for the provider, the session and the host's bindings rule. The suite runs from the repository root with its address space capped (4 GiB), its CPU time capped (60 s) and its output written to a file with a size limit,")
w("because a mutant that loops hands a suite an endless stream (the first sweep's one deleted `m_inbox.erase(first)` did exactly that, and filled the box's memory through the harness's own pipe).")
w("")
w("`patches/<id>.patch` is each mutant as `git diff`; apply it to a clean checkout of the commit, build, run, and revert (`git checkout -- <file>`). The harness is in this folder (`mutate.py`, `mutants.py`, `sweep.py`,")
w("`make_readme.py`): it needs the worktree path in `WT` and a built tree in `WT/build`. **A mutant a suite cannot kill is a finding, and the answer is a test or a written reason: never a mutant dropped.**")
w("")

counts = {"KILLED": 0, "ALIVE": 0, "DOES-NOT-BUILD": 0}
for m in MUTANTS:
    counts[results[m["id"]]["verdict"]] = counts.get(results[m["id"]]["verdict"], 0) + 1
w("## The review pass of round 1 (same day, `w01` to `w24`)")
w("")
w("Two reviewers found real defects in round 1 and the fix pass changed code: `HotReloadEngine::unload()` (it unregisters the plugin's scripts only for a module that engine opened), the `SimulationHost` constructor (a peer loads no plugin of its own when scripts are registered), `QueuedInputProvider` (bounded by a WINDOW that follows the run, not by a count), `RecordingSession::SetUp` (refuses to record or replay over a provider that was handed in), and the two decoders (a null buffer that claims bytes is `TooShort`). Every one of those statements is mutated here, on a scratch worktree of the commit that carries the fixes and their tests (`w01` to `w24`), and the mutants of the provider and the session (`p11` to `p22`, `s01` to `s06`) were run again on the new code: `p12` to `p15` and `p19` were written for the count-bounded queue and are rewritten for the window (their patches are the new ones).")
w("")
w("The first run of the w-series left TWO findings and one equivalent, and they were answered before the final run:")
w("")
w("- `w02` (the window's start could move back: `m_floor = floor` for the max) was ALIVE. A run never asks for an earlier tick, but the class does not rely on it. One check was added to the queue's follow-the-run block: an ask for tick 2 after tick 7 was handed reopens nothing. Now killed by test_replay.")
w("- `w17` (only the host that sets the bindings up loads the plugin: the `PluginScriptCount() == 0` half of the constructor's condition removed) was killed by the constructor's SOURCE TEXT alone, and by nothing that runs. A leg was added to the plugin's ownership case: with the loader gone and a peer alive, a host built next loads the plugin again and runs the solo world. Now killed by the leg as well.")
w("- `w24` (the datagram decoder reads the body before it checks the seal, so a version this build does not know that is sealed another way reads BadVersion and not BadChecksum) was written for the one check the card's own review asked for: the README and the case's name said a version and a kind are named \"before anything else\", which is not the order (size, then seal, then version, then kind). It was run BY HAND, the mutated object linked ahead of the suite's own archive, outside a worktree, and is killed by the 248 single-bit flips that already pinned the order and by the new check.")
w("- `p20` (the floor overflows at the last tick) is now equivalent, with its reason in the table: it was killed in the first pass by a case that has since been rewritten, and the window's own first statement makes the saturation redundant.")
w("")
w("`w12` is killed by a segmentation fault (a null buffer read, with no assertion line before it): that is the defect the finding named, shown by the crash it caused, and the kill is a poor message. `w20` plants a `<chrono>` include in `TickInputProvider.cpp` and is killed by the no-clock scan that now reads that file.")
w("")
w("## The mutants (%d)" % len(MUTANTS))
w("")
w("%d killed by a suite, %d alive (each argued equivalent below), %d did not build." % (counts["KILLED"], counts["ALIVE"], counts["DOES-NOT-BUILD"]))
w("")
w("| Id | File | What it breaks | Caught by |")
w("|---|---|---|---|")
for m in MUTANTS:
    r = results[m["id"]]
    CURRENT_ID = m["id"]
    note = caught_by(r) if (m["id"] in RERUN or m["id"] not in OLD_CELLS) else OLD_CELLS[m["id"]]
    if m["id"] in EQUIV:
        note = "ALIVE, " + EQUIV[m["id"]]
    if m["id"] == "w17":
        note = "test_simdriver: the constructor's source text, and (since the review pass) the plugin's ownership case, whose last leg builds a host after the loader is gone: it finds no plugin script, loads nothing, and the case's `guardedCase` reports that the host threw for a script nobody registered"
    w("| %s | `%s` | %s | %s |" % (m["id"], m["file"].replace("src/core/", ""), m["name"], note))
w("")

first = {}
for l in open(os.path.join(EV, "results-first-pass.jsonl")):
    r = json.loads(l)
    first[r["id"]] = r
survivors = [i for i, r in first.items() if r["verdict"] == "ALIVE"]
w("## What the first pass left alive, and what was done")
w("")
w("The first pass of this list ran against the tests of the step commits and left these alive. Each is either a test added in the closing commit (the mutant then dies, and the pass above is the second one) or an argued equivalent.")
w("")
w("| Id | What it breaks | What was done |")
w("|---|---|---|")
DONE = {
    "p20": "test added: the last tick there is (`UINT64_MAX`) is handed and nothing below it can be queued again (`testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun`)",
    "n12": "test added: a value past the top that still fits the bits the range takes (6 and 7 in 0..5) is refused by the range (`testARangeIsTheFewestBitsThatHoldItsWidth`)",
    "l08": "test added: a datagram to port 0 is nobody's and does not reach the first endpoint (`testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError`)",
    "h05": EQUIV["h05"],
    "n32": EQUIV["n32"],
    "n33": EQUIV["n33"],
}
for i in survivors:
    m = next(x for x in MUTANTS if x["id"] == i)
    w("| %s | %s | %s |" % (i, m["name"], DONE.get(i, "?")))
w("")
w("Six mutants of the first run were not mutants (`h07` to `h09` did not apply or did not build because of the string concatenation they wrote, `n19`, `n24` and `n32` left an unused name that WERROR refuses): they were corrected and run again, and are in the table above in their final form.")
w("")

sweep = [json.loads(l) for l in open(os.path.join(EV, "sweep.jsonl"))]
alive1 = [json.loads(l) for l in open(os.path.join(EV, "sweep-alive-round1.jsonl"))]
from collections import Counter
c = Counter(r["verdict"].split(":")[0] for r in sweep)
w("## The statement sweep")
w("")
w("One statement (one line ending in `;`) deleted at a time from the functions of round 1 whose behaviour a replay, a hash or a packet depends on: all of `TickInputProvider.cpp`, `net/LoopbackTransport.cpp`,")
w("`net/TickCommand.cpp` and `net/BitStream.cpp`, `SimulationHost.cpp`'s `BindingsKey`, `ClaimBindings` and `~LiveHost`, and the two places `RecordingSession.cpp` installs a provider and the one that asks it.")
w("")
total = len(sweep)
w("%d statements: **%d killed by a suite, %d do not build** (a deleted declaration, a deleted `return` of a function that returns a value: the compiler refuses them), **%d alive** after the second pass. The first pass left %d alive:" % (
    len(sweep), c["killed"], c["does-not-build"], c["alive"], len(alive1)))
w("")
w("| Statement | File and line (of the commit the sweep ran on) | First pass | What was done |")
w("|---|---|---|---|")
second = {(r["file"], r["line"]): r for r in sweep}
REASON = {
    ("src/core/net/TickCommand.cpp", 54): "equivalent: `WriteBits(slot, 4)` refuses a slot of 16 or more by its own fit check, so the encoder answers false either way",
    ("src/core/net/TickCommand.cpp", 55): "equivalent: a count of 0 fails the next statement's `newestTick < count - 1` (or the 4-bit fit of `count - 1` for a newest tick of the largest value) and a count of 17 fails the fit of 16 in four bits",
    ("src/core/net/TickCommand.cpp", 76): "test added: a refused body decode leaves the caller's packet empty (`testADecodeThatRefusesLeavesNothingBehind`)",
    ("src/core/net/TickCommand.cpp", 114): "test added: the same for a refused datagram decode",
    ("src/core/net/BitStream.cpp", 65): "equivalent: `WriteVarUint`'s guard repeats the one `WriteBits` begins with, which refuses the first group",
    ("src/core/net/BitStream.cpp", 80): "equivalent: `WriteRange`'s guard repeats `WriteBits`'s, and a range of one value writes `WriteBits(0, 0)`, which refuses first",
    ("src/core/net/BitStream.cpp", 88): "test added: a failed writer's `AlignToByte` does not move the bit count (`testAFailedStreamStaysFailedInEveryCallAndANullBufferIsRefused`)",
    ("src/core/net/BitStream.cpp", 95): "test added: a failed writer's `WriteBytes` writes nothing (same case)",
    ("src/core/net/BitStream.cpp", 97): "test added: three bytes from a null buffer are refused and not read (same case)",
    ("src/core/net/BitStream.cpp", 138): "equivalent: after a failed read `ReadBits` returns 0, which ends the first group with the value the guard returns, and a later group fails on its own",
    ("src/core/net/BitStream.cpp", 153): "test added: ten continuation bytes are refused as a failure, not read as 0 (`testAVarintThatNeverEndsAndAnInvertedRangeAreFailuresOfTheReader`)",
    ("src/core/net/BitStream.cpp", 162): "equivalent: a failed reader's `ReadBits` returns 0 and the sum is `lo`",
    ("src/core/net/BitStream.cpp", 164): "test added: an inverted range fails the reader (same case)",
    ("src/core/net/BitStream.cpp", 165): "equivalent: the `fail()` before it makes every later read return 0 without moving, and `lo + 0` is the value it returns (its neighbour, the `fail()`, is killed)",
    ("src/core/net/BitStream.cpp", 169): "equivalent: the same sum, `lo + 0`",
    ("src/core/net/BitStream.cpp", 178): "equivalent: `ReadBits` is sticky, so the padding read after a failure returns 0 and changes nothing",
    ("src/core/SimulationHost.cpp", 50): "unobservable here: the mutex guards the claim against two threads building hosts at once, which a host is not built from (Input is not thread safe either) and no suite does; a TSan run with two threads would see it",
    ("src/core/SimulationHost.cpp", 67): "unobservable here: the same mutex in the destructor",
    ("src/core/RecordingSession.cpp", 81): "test added: a session handed both a replay path and a record path replays and records nothing over it (`testTheSessionMakesTheProviderItsKindOfRunNeeds`)",
}
for r in alive1:
    key = (r["file"], r["line"])
    after = second.get(key, {}).get("verdict", "?")
    what = REASON.get(key, "?")
    w("| `%s` | `%s:%d` | alive | %s%s |" % (r["text"].replace("||", "or").replace("|", "/")[:70], r["file"].replace("src/core/", ""), r["line"], what, "" if after in ("alive",) else " (now %s)" % after))
w("")
w("Everything else of the %d statements was killed by a suite or does not build: the full list is `sweep.jsonl` in the evidence folder on the cloud box and is reproduced by `sweep.py`." % total)
w("")
w("## What this does not hold")
w("")
w("- The wire's own statements are held by `test_netwire` alone, and nothing outside it calls them yet: a wrong byte there does not move a replay, a hash or a game. Round 2 and 3 add the callers.")
w("- The mutants were run with GCC 13.3 in Release. A mutant that is undefined behaviour (`n14`, a reader with no bound) was killed by an assertion or an abort here, and might be silent under another compiler: the suite's own bounds cases are what hold that, not this table.")
w("- `SimulationHost.cpp`'s mutex is held by nothing (above).")
w("- Not mutated: the rest of the constructor of `SimulationHost` (its statements were moved by HU17 C6 and are held by source-text cases that this round did not touch; the plugin line is `w16` to `w18`) and of `HotReloadEngine` (the module load, the copies, the watcher; its `unload` is `w15`).")
w("- The statement sweep above ran on the commit before the review pass: the line numbers are that commit's. The statements the pass added or changed (`Push`, `BeginTick`, `AdvanceFloor`, `SetUp`'s refusal, the two null guards, `unload`'s guard, the constructor's plugin line) are covered by `w01` to `w24`, which delete or alter each of them.")
open(os.path.join(OUT, "README.md"), "w", encoding="utf-8").write("\n".join(lines) + "\n")
print("written", len(lines), "lines")

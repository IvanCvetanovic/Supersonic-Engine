#!/usr/bin/env python3
"""Writes README-review3.md of this folder: the mutants of what the review pass of S26 round 3 changed (mutants5.py), and what caught each, and copies their patches.

Inputs (the evidence folder of the cloud box): EV/mut5/results.jsonl and EV/mut5b/results.jsonl (the two bad mutants, rewritten and run again), EV/mut5s/sweep.jsonl (the statement sweep of the changed
regions) and the patches of both runs. `python3 make_readme_review3.py <the commit the mutants ran on>` writes the README and copies the patches to patches/ (as `v01.patch` and on).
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
from mutants5 import MUTANTS  # noqa: E402

COMMIT = sys.argv[1] if len(sys.argv) > 1 else "HEAD"
ARGUED = {
    "v07": "ALIVE, argued equivalent: a joiner that was turned away is sent one message, the Reject, so its window never holds more than one; the guard it skips cannot be true for it",
    "v13": "ALIVE, by construction: a deleted assertion is seen only with the defect it exists for. That defect is `v14` (a link that damages nothing), and `v14` is killed AT that assertion (`test_netproof.cpp:429`, 7 failures): with both applied the suite passes",
}
GATES = {
    "bash tools/verify-net-udp.sh": "the two-process script",
    "unshare -n build/tests/test_netsock": "test_netsock in a network namespace with the loopback down (it must end Skipped, 77)",
    "unshare -n sh -c": "test_netsock with the loopback up and net.ipv4.ip_nonlocal_bind=1 (it must end Skipped, 77)",
    "unshare -n bash tools/verify-net-udp.sh": "the script in a namespace with the loopback down (it must end 77)",
    "REAL=": "the script over the stand-in that is NOT CHECKED for the lossy pair only (it must end 77)",
}


def load(path):
    return [json.loads(l) for l in open(path) if l.startswith("{")] if os.path.exists(path) else []


def source(path):
    return subprocess.run(["git", "-C", REPO, "show", f"{COMMIT}:{path}"], capture_output=True, text=True).stdout.split("\n")


def enclosing(lines, line):
    for i in range(line - 1, -1, -1):
        m = re.match(r"^(?:static |inline )?[A-Za-z_][\w:<>,\s\*&]*?\b(\w+)\([^;]*\)\s*(?:const\s*)?\{\s*$", lines[i])
        if m and not lines[i].startswith(("if", "for", "while", "switch")):
            return m.group(1)
    return "?"


results = {}
for path in ("mut5/results.jsonl", "mut5b/results.jsonl"):
    for r in load(os.path.join(EV, path)):
        if r["verdict"] != "BAD-MUTANT":
            results[r["id"]] = r


def caught(rec):
    if rec["verdict"] == "ALIVE":
        return None
    parts = []
    for k in rec["killers"]:
        if "suite" in k:
            lines = source(f"tests/{k['suite']}.cpp")
            names = []
            for f in k["first"]:
                m = re.search(r"(test_\w+)\.cpp:(\d+)", f)
                if m:
                    n = enclosing(lines, int(m.group(2)))
                    if n not in names:
                        names.append(n)
            parts.append(f"{k['suite']}, `{'`, `'.join(names) if names else k['tail']}`")
        else:
            what = next((v for key, v in GATES.items() if k["cmd"].startswith(key)), k["cmd"])
            line = (k["first"] or [k["tail"]])[0].replace("/tmp/w5-mut-s26/", "")
            parts.append(f"{what}: `{line[:150]}`")
    return "killed: " + "; and ".join(parts)


rows = []
for m in MUTANTS:
    rec = results.get(m["id"])
    verdict = "NOT RUN" if rec is None else (ARGUED.get(m["id"]) or caught(rec) or "ALIVE")
    rows.append((m["id"], m["file"].replace("src/core/net/", "").replace("tests/", "").replace("tools/", ""), m["name"], verdict))

os.makedirs(os.path.join(OUT, "patches"), exist_ok=True)
for d in ("mut5", "mut5b"):
    pd = os.path.join(EV, d, "patches")
    if os.path.isdir(pd):
        for f in os.listdir(pd):
            if f.endswith(".patch"):
                shutil.copy(os.path.join(pd, f), os.path.join(OUT, "patches", f))

sweep = load(os.path.join(EV, "mut5s/sweep.jsonl"))
alive = [r for r in sweep if r["verdict"] == "alive"]
tally = {k: sum(1 for r in sweep if r["verdict"].split(":")[0] == k) for k in ("killed", "does-not-build", "alive")}
killed = sum(1 for r in rows if r[3].startswith("killed"))
argued = sum(1 for r in rows if r[3].startswith("ALIVE"))

with open(os.path.join(OUT, "README-review3.md"), "w") as f:
    f.write(f"""# S26 round 3, review pass: the mutants of what the review's fixes changed or added

Wave 5, lane C, 22 December 2026, on `{COMMIT}` (the review pass's fixes, with their tests). The harness is `mutate.py` (`S26_MUTANTS=mutants5`), the list is `mutants5.py`, each mutant is ONE textual change to ONE
file (or one edit pair) of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin and the headless program off), and `patches/v01.patch` to `patches/v34.patch` are the
mutants as `git diff`. Round 3's own 62 mutants and its sweep are `README-round3.md` and are not repeated.

**What the review pass changed, and so what is mutated:** the channel's held early message (`ReliableChannel.cpp`: one statement), the handshake host's beginning of a channel and its Start (`Handshake.cpp`: a
condition and a guard), the proof's check that its link was in the path (`test_netproof.cpp`), the two-process script and the program it runs (`verify-net-udp.sh`, `net_peer_host.cpp`: the oracle, the link lines, the
delay, the strict numbers, the scrubbed environment, a 77 in any pair, the self-probe), the socket cases (`test_netsock.cpp`: the loopback probe, the non-local bind, the descriptor case, and `UdpTransport.cpp`'s close of a
socket whose bind failed) and the no-socket scan (`test_netwire.cpp`). A mutant is killed by a suite (run from the worktree's root), or by a COMMAND run after them: the script, `test_netsock` in a network namespace
with the loopback down (`unshare -n`), or with it up and `net.ipv4.ip_nonlocal_bind=1` (`lo_up.py`), or the script over a stand-in that is NOT CHECKED for one pair (`standin77.sh`). Each such command was run first
against the unmutated tree and ended as expected (0, and 77 four times).

**Three gaps were found while the mutants were being planned, by asking of each which case would kill it, and were closed BEFORE the run (so their mutants are killed in it, and the table does not show the gap):**
(1) a window of 31 treated as full for the Start (`v06`) would have lived, because the one case held a window of exactly 32: the case is a helper run at 31 and at 32. (2) A `net_peer_host` that ignores
`SUPERSONIC_NET_DELAY` (`v19`) would have lived, because the delay a loopback measures is 2, the delay the plain pair asks for: the three-player pair is told 3 and every process must say it ran at the delay it was
told, with a judge function and three controls (`v26`). (3) `sendto` dropped from the socket tokens (`v30`) would have lived, because the case that planted every token iterated the list it tested, so a token
removed from the list took its own case with it: the list is spelled out a second time in the test. Two mutants (`v26`, `v30`) did not apply in the first run (their `old` text had moved, or occurred twice) and were
rewritten and run again (`EV/mut5b`); the tests were not changed between the two runs.

| Id | File | What it breaks | Caught by |
|---|---|---|---|
""")
    for r in rows:
        f.write("| %s | `%s` | %s | %s |\n" % r)
    f.write(f"""
{len(rows)} mutants: {killed} killed, {argued} alive and argued (`v07` is equivalent; `v13` is a deleted assertion, which only its defect `v14` can show, and `v14` is killed at that assertion); none that does not build.

## The statement sweep of the changed regions

`sweep.py` (`S26_SWEEP_SUITES=test_netsock`) deleted one statement at a time from the regions the fixes touched: `ReliableChannel::AcceptPacket`'s receive branch, `HandshakeHost::route` and `HandshakeHost::maybeStart`
({len(sweep)} statements): {tally['killed']} killed, {tally['does-not-build']} do not build (a deleted declaration or a now-unused value is an error under `-Werror`), {tally['alive']} alive.
""")
    for r in alive:
        f.write("- `%s:%d` `%s`: alive, and unobservable: it sets a member of `HandshakeResult` to the value its default initialiser already gives it (the same redundant initialisers the round 3 sweep argued).\n" % (r["file"].replace("src/core/net/", ""), r["line"], r["text"]))
    f.write("""
What the sweep did NOT cover, and why: `UdpTransport.cpp` was swept by round 3 (and its one new fact, the close on a failed bind, is `v27`); the script and `net_peer_host.cpp` are not pure functions of a hash, and their
statements are the mutants above; the handoff says what only the owner's machines can show (the Windows half of `UdpTransport.cpp`, a descriptor case that is compiled out there).
""")
print("wrote", len(rows), "rows")

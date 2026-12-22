#!/usr/bin/env python3
"""S26 round 1 mutation harness (kept outside git; the patches it writes are kept in the repository).

For each mutant: apply one textual replacement to a file of the scratch worktree, build the named suites, run them from the
worktree root, write `git diff` as a patch, restore the file. A mutant that does not build is "does not build" and counts for nothing.

usage: mutate.py <ids-or-all>
Round 2 (steps 3 and 4) uses the same harness: S26_MUTANTS=mutants2 S26_MUT_OUT=/home/user/w5-evidence/S26/mut2 mutate.py all
"""
import importlib
import json
import os
import re
import subprocess
import sys

WT = "/tmp/w5-mut-s26"
OUT = os.environ.get("S26_MUT_OUT", "/home/user/w5-evidence/S26/mut")
PATCHES = os.path.join(OUT, "patches")
BUILD = os.path.join(WT, "build")

NET = ["test_netwire"]
CORE = ["test_replay", "test_simdriver"]

_MODULE = importlib.import_module(os.environ.get("S26_MUTANTS", "mutants"))
MUTANTS = _MODULE.MUTANTS
SUITES = getattr(_MODULE, "SUITES", None)


def sh(cmd, **kw):
    return subprocess.run(cmd, shell=True, cwd=kw.pop("cwd", WT), capture_output=True, text=True, **kw)


def run_suite(name):
    exe = os.path.join(BUILD, "tests", name)
    outfile = "/tmp/w5-mut-s26-out.txt"
    try:
        r = subprocess.run(["bash", "-c", 'ulimit -v 4194304; ulimit -t 60; ulimit -f 20000; exec "$0" > ' + outfile + ' 2>&1', exe], cwd=WT, timeout=90)
    except subprocess.TimeoutExpired:
        return 124, ["timeout after 90 s"], "timeout"
    with open(outfile, "rb") as f:
        out = f.read().decode("utf-8", "replace")
    lines = [l for l in out.splitlines() if l.strip()]
    fails = [l for l in lines if "FAIL" in l or "fatal" in l.lower() or "logic_error" in l or "terminate" in l.lower()]
    tail = lines[-1] if lines else ""
    return r.returncode, fails[:3], tail


def main():
    want = sys.argv[1] if len(sys.argv) > 1 else "all"
    results_path = os.path.join(OUT, "results.jsonl")
    ids = None if want == "all" else set(want.split(","))
    os.makedirs(PATCHES, exist_ok=True)
    for m in MUTANTS:
        if ids is not None and m["id"] not in ids:
            continue
        path = os.path.join(WT, m["file"])
        with open(path, encoding="utf-8") as f:
            text = f.read()
        # one replacement, or `edits`: several, each of which must occur exactly once (a mutant that deletes two statements that guard each other)
        edits = m.get("edits") or [(m["old"], m["new"])]
        mutated = text
        bad = None
        for old, new in edits:
            if mutated.count(old) != 1:
                bad = "old text occurs %d times" % mutated.count(old)
                break
            mutated = mutated.replace(old, new)
        if bad:
            rec = {"id": m["id"], "verdict": "BAD-MUTANT", "why": bad}
            print(json.dumps(rec))
            with open(results_path, "a") as f:
                f.write(json.dumps(rec) + "\n")
            continue
        with open(path, "w", encoding="utf-8") as f:
            f.write(mutated)
        suites = m.get("suites", SUITES or (NET if m["file"].startswith("src/core/net/") else CORE))
        try:
            b = sh("ninja -C build -j2 " + " ".join(suites) + " 2>&1 | tail -30")
            built = "FAILED" not in b.stdout and "error:" not in b.stdout
            rec = {"id": m["id"], "name": m["name"], "file": m["file"], "suites": suites}
            if not built:
                rec["verdict"] = "DOES-NOT-BUILD"
                rec["detail"] = b.stdout[-400:]
            else:
                killers = []
                for s in suites:
                    code, fails, tail = run_suite(s)
                    if code != 0:
                        killers.append({"suite": s, "exit": code, "first": fails, "tail": tail})
                        if not m.get("run_all"):
                            break
                rec["verdict"] = "KILLED" if killers else "ALIVE"
                rec["killers"] = killers
            diff = sh("git diff -- " + m["file"]).stdout
            with open(os.path.join(PATCHES, m["id"] + ".patch"), "w") as f:
                f.write(diff)
        finally:
            sh("git checkout -- " + m["file"])
        print(json.dumps(rec))
        sys.stdout.flush()
        with open(results_path, "a") as f:
            f.write(json.dumps(rec) + "\n")
    # leave the tree built clean so the next run starts from the unmutated objects
    sh("ninja -C build -j2 " + " ".join(sorted(set(SUITES or (NET + CORE)))) + " 2>&1 | tail -3")


if __name__ == "__main__":
    main()

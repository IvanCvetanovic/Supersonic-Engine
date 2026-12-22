#!/usr/bin/env python3
"""Statement-deletion sweep: delete one statement (one line) at a time from the pure functions of round 1, build, run.

usage: sweep.py <file>[:first:last] [<file> ...]
Writes /home/user/w5-evidence/S26/mut/sweep.jsonl, one line per statement: killed / alive / does-not-build.
"""
import json
import os
import re
import subprocess
import sys

WT = "/tmp/w5-mut-s26"
OUT = os.environ.get("S26_MUT_OUT", "/home/user/w5-evidence/S26/mut")
BUILD = os.path.join(WT, "build")
# Round 2 (steps 3 and 4): S26_SWEEP_SUITES=test_netlink S26_MUT_OUT=/home/user/w5-evidence/S26/mut2 sweep.py src/core/net/NetClock.cpp ...
_ROUND2 = os.environ.get("S26_SWEEP_SUITES")
NET = _ROUND2.split(",") if _ROUND2 else ["test_netwire"]
CORE = [] if _ROUND2 else ["test_replay", "test_simdriver"]

STMT = re.compile(r"^\s+(?!//)(?!\*)(?!case |default:|else\b|\}|\{)[^\s].*;\s*(//.*)?$")
SKIP = re.compile(r"^\s*(?:return\b.*;|break;|continue;|\}\s*while|static_assert|using |constexpr |const |namespace)")


def sh(cmd):
    return subprocess.run(cmd, shell=True, cwd=WT, capture_output=True, text=True)


def run(s):
    # the child's output goes to a file with a size limit (a mutant that loops forever must not fill this process's memory), and only its exit status is read
    r = subprocess.run(["bash", "-c", 'ulimit -v 4194304; ulimit -t 60; ulimit -f 20000; exec "$0" > /tmp/w5-mut-s26-out.txt 2>&1', os.path.join(BUILD, "tests", s)],
                       cwd=WT, timeout=90)
    return r.returncode


def main():
    files = sys.argv[1:]
    res = os.path.join(OUT, "sweep.jsonl")
    done = set()
    if os.path.exists(res):
        for l in open(res):
            r = json.loads(l)
            done.add((r["file"], r["line"]))
    for spec in files:
        parts = spec.split(":")
        rel = parts[0]
        lo = int(parts[1]) if len(parts) > 1 else 0
        hi = int(parts[2]) if len(parts) > 2 else 10 ** 9
        path = os.path.join(WT, rel)
        with open(path, encoding="utf-8") as f:
            lines = f.read().split("\n")
        suites = NET if rel.startswith("src/core/net/") else CORE
        # statements: a line that ends in ';' inside a function body (indent >= 4), not a pure declaration with no effect
        candidates = []
        depth_free = True
        for i, line in enumerate(lines):
            if not STMT.match(line) or not (lo <= i + 1 <= hi):
                continue
            if line.lstrip().startswith(("//", "///")):
                continue
            if re.match(r"^\s*(static_assert|using |typedef )", line):
                continue
            candidates.append(i)
        for i in candidates:
            if (rel, i + 1) in done:
                continue
            only = os.environ.get("SWEEP_ONLY")
            if only and ("%s:%d" % (rel, i + 1)) not in only.split(","):
                continue
            orig = lines[i]
            mutated = lines[:i] + lines[i + 1:]
            with open(path, "w", encoding="utf-8") as f:
                f.write("\n".join(mutated))
            try:
                b = sh("ninja -C build -j2 " + " ".join(suites) + " 2>&1 | tail -20")
                if "FAILED" in b.stdout or "error:" in b.stdout:
                    verdict = "does-not-build"
                else:
                    verdict = "alive"
                    for s in suites:
                        try:
                            if run(s) != 0:
                                verdict = "killed:" + s
                                break
                        except subprocess.TimeoutExpired:
                            verdict = "killed:" + s + ":timeout"
                            break
            finally:
                with open(path, "w", encoding="utf-8") as f:
                    f.write("\n".join(lines))
            rec = {"file": rel, "line": i + 1, "text": orig.strip(), "verdict": verdict}
            print(json.dumps(rec))
            sys.stdout.flush()
            with open(res, "a") as f:
                f.write(json.dumps(rec) + "\n")
    sh("ninja -C build -j2 " + " ".join(sorted(set(NET + CORE))) + " 2>&1 | tail -3")


if __name__ == "__main__":
    main()

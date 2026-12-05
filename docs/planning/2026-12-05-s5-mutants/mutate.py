#!/usr/bin/env python3
"""Mutation runner for card S5.

Works ONLY in a scratch worktree (refuses anything else): for each mutant it applies one deliberate defect to a source file, saves
the diff as a patch, builds the targets that should notice it, runs them (and the picture check when asked), records which gate
failed, and reverts. `git diff` is the patch format, so the owner can replay any of them with `git apply`.

usage: mutate.py <scratch worktree> <build dir relative to it> <mutants.py> <out dir for the patches and results.tsv> [ids...]
"""
import os
import subprocess
import sys
import time

WORK, BUILD, SPEC, OUT = sys.argv[1:5]
ONLY = set(sys.argv[5:])
WORK = os.path.abspath(WORK)
if not WORK.startswith("/tmp/") or "mut" not in os.path.basename(WORK):
    sys.exit("refusing to mutate %s: not a scratch worktree (/tmp/...mut...)" % WORK)
os.makedirs(OUT, exist_ok=True)

ns = {}
exec(open(SPEC).read(), ns)
MUTANTS = ns["MUTANTS"]


def run(cmd, **kw):
    return subprocess.run(cmd, cwd=WORK, text=True, capture_output=True, **kw)


def revert():
    run(["git", "checkout", "--", "."])


results = open(os.path.join(OUT, "results.tsv"), "a")
for m in MUTANTS:
    if ONLY and m["id"] not in ONLY:
        continue
    started = time.time()
    path = os.path.join(WORK, m["file"])
    original = open(path, newline="").read()
    if original.count(m["old"]) != 1:
        results.write("%s\t%s\tANCHOR\tmatched %d times\t\n" % (m["id"], m["name"], original.count(m["old"])))
        results.flush()
        print("%s: anchor matched %d times" % (m["id"], original.count(m["old"])))
        continue
    try:
        open(path, "w", newline="").write(original.replace(m["old"], m["new"], 1))
        diff = run(["git", "diff", "--", m["file"]]).stdout
        open(os.path.join(OUT, "%s-%s.patch" % (m["id"], m["name"])), "w").write(diff)
        build = run(["ninja", "-C", BUILD, "-j2"] + m["targets"])
        if build.returncode != 0:
            tail = (build.stdout + build.stderr).strip().splitlines()[-3:]
            results.write("%s\t%s\tNOBUILD\t%s\t\n" % (m["id"], m["name"], " | ".join(tail)[:200]))
            results.flush()
            print("%s: did not build" % m["id"])
            continue
        caught = []
        for test in m["tests"]:
            if test.startswith("script:"):
                r = run(["bash", "-c", test[len("script:"):]], timeout=1200)
                name = test[len("script:"):].split()[0]
            else:
                r = run([os.path.join(BUILD, "tests", test)], timeout=900)
                name = test
            if r.returncode not in (0, 77):
                out = r.stdout + r.stderr
                summary = [l for l in out.splitlines() if " checks, " in l]
                caught.append("%s (exit %d%s)" % (name, r.returncode, ", " + summary[-1].split(":")[-1].strip() if summary else ""))
        verdict = "CAUGHT" if caught else "MISSED"
        results.write("%s\t%s\t%s\t%s\t%.0fs\n" % (m["id"], m["name"], verdict, "; ".join(caught), time.time() - started))
        results.flush()
        print("%s %s: %s %s" % (m["id"], m["name"], verdict, "; ".join(caught)))
    finally:
        revert()
results.close()

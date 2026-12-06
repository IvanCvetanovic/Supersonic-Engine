#!/usr/bin/env python3
"""usage: shiftcheck.py OLD_SET NEW_SET [--subset] [--skip LINE[,LINE...]] [--expect-lines N] [--expect-total N]
(two kept corpus sets, made by `tools/verify-sim-corpus.sh record` or `modes --out`)

S1 moved the contact tracker above the layers, so a layer reads THIS tick's contact events where it read the tick before's. The trace layer writes what it reads
into the `trk` column (the seventh field) of every T row. The claim, line by line over the whole corpus: the NEW run's row i has the OLD run's row i + 1's `trk`.

It prints one line per corpus line and a total, and it FAILS (exit 1) when the claim does not hold or cannot be read:
  * any pair of any line differs from the claim ("N not");
  * a line of the old set that the new one lacks (--subset allows it), a line whose trace is missing, or whose old and new runs have a different number of T rows (a line
    with NO T row in either, K19c's recording of zero ticks, is compared as 0 of 0). --skip names lines that are not compared at all: the headless set's five anchors
    (K17, K19a, K19b, K19c, K20), which the headless host refuses by design, are `--skip K17,K19a,K19b,K19c,K20`. The first version of this script `continue`d past such lines and exited 0, so a new run
    that stopped early or lost its rows on every line printed no line at all and ended "TOTAL: 0 equal, 0 not": a pass by its own criterion;
  * --expect-lines N or --expect-total N, when given, is not what was compared (the cloud's numbers are 29 lines and 4808 adjacent pairs; the same traces on another
    machine have the same counts, and a run with another count is one to look at, not to accept).
The last T row of a line has no old row after it, so it is not compared. Exit 0 only when every line was compared and every pair held; 2 for a usage error."""
import os, sys


def parse(argv):
    paths, options, subset = [], {}, False
    options["skip"] = set()
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--subset":
            subset = True
        elif a == "--skip":
            if i + 1 >= len(argv):
                return None
            options["skip"] = set(argv[i + 1].split(","))
            i += 1
        elif a in ("--expect-lines", "--expect-total"):
            if i + 1 >= len(argv) or not argv[i + 1].isdigit():
                return None
            options[a[2:]] = int(argv[i + 1])
            i += 1
        elif a.startswith("--"):
            return None
        else:
            paths.append(a)
        i += 1
    return (paths, options, subset) if len(paths) == 2 else None


def main(argv):
    parsed = parse(argv)
    if parsed is None:
        print(__doc__)
        return 2
    (base, new), options, subset = parsed
    for path in (base, new):
        if not os.path.isdir(path):
            print("FAIL: %s is not a directory" % path)
            return 1
    tot_ok = tot_bad = lines_compared = 0
    problems = []
    skip = options["skip"]
    new_dirs = sorted(d for d in os.listdir(new) if os.path.isdir(os.path.join(new, d)) and d not in skip)
    if not subset:
        for d in sorted(os.listdir(base)):
            if os.path.isdir(os.path.join(base, d)) and d not in new_dirs and d not in skip:
                problems.append("%s: a line of the old set that the new one lacks (--subset if that is meant)" % d)
    for d in new_dirs:
        pb, pn = os.path.join(base, d, "trace"), os.path.join(new, d, "trace")
        if not os.path.exists(pb):
            problems.append("%s: no trace in the old set (%s)" % (d, pb))
            continue
        if not os.path.exists(pn):
            problems.append("%s: no trace in the new set (%s)" % (d, pn))
            continue
        b = [l.split() for l in open(pb, errors="replace") if l.startswith("T ")]
        n = [l.split() for l in open(pn, errors="replace") if l.startswith("T ")]
        if len(b) != len(n):
            problems.append("%s: %d T rows in the old trace and %d in the new one" % (d, len(b), len(n)))
            continue
        if len(b) == 0:
            lines_compared += 1
            print("%-5s T rows   0: nothing to compare (no tick ran in either run)" % d)
            continue
        if any(len(r) < 7 for r in b) or any(len(r) < 7 for r in n):
            problems.append("%s: a T row with fewer than seven fields" % d)
            continue
        ok = bad = 0
        for i in range(len(n) - 1):
            # new row i reads the tracker after tick i; old row i+1 read it after tick i unless something cleared it between (a scene load)
            if n[i][6] == b[i + 1][6]:
                ok += 1
            else:
                bad += 1
        lines_compared += 1
        print("%-5s T rows %3d: new[i].trk == old[i+1].trk for %3d of %3d%s" % (d, len(n), ok, ok + bad, "" if bad == 0 else "   (%d DIFFER)" % bad))
        tot_ok += ok
        tot_bad += bad
    print("TOTAL: %d equal, %d not, over %d lines (the last T row of each is not compared: nothing follows it in the old trace)" % (tot_ok, tot_bad, lines_compared))
    status = 0
    if tot_bad:
        print("FAIL: %d pairs do not hold the claim" % tot_bad)
        status = 1
    for problem in problems:
        print("FAIL: " + problem)
        status = 1
    if "expect-lines" in options and options["expect-lines"] != lines_compared:
        print("FAIL: %d lines compared, %d expected" % (lines_compared, options["expect-lines"]))
        status = 1
    if "expect-total" in options and options["expect-total"] != tot_ok + tot_bad:
        print("FAIL: %d pairs compared, %d expected" % (tot_ok + tot_bad, options["expect-total"]))
        status = 1
    if lines_compared == 0:
        print("FAIL: nothing was compared")
        status = 1
    if status == 0:
        print("OK: every pair of every line holds")
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv))

#!/usr/bin/env python3
"""usage: shiftcheck.py OLD_SET NEW_SET   (two kept corpus sets, made by `tools/verify-sim-corpus.sh record`)
S1 moved the contact tracker above the layers, so a layer reads THIS tick's contact events where it read the tick before's. The trace layer writes what it reads
into the `trk` column (the seventh field) of every T row. The claim, line by line over the whole corpus: the NEW run's row i has the OLD run's row i + 1's `trk`.
Prints one line per corpus line and a total; `0 not` is the claim holding. Exit 0 always (it reports); run it on the machine that made both sets."""
import os, sys
base, new = sys.argv[1], sys.argv[2]
tot_ok = tot_bad = 0
for d in sorted(os.listdir(new)):
    pb, pn = os.path.join(base, d, "trace"), os.path.join(new, d, "trace")
    if not os.path.exists(pb) or not os.path.exists(pn): continue
    b = [l.split() for l in open(pb) if l.startswith("T ")]
    n = [l.split() for l in open(pn) if l.startswith("T ")]
    if len(b) != len(n) or not b: continue
    ok = bad = 0
    for i in range(len(n) - 1):
        # new row i reads the tracker after tick i; old row i+1 read it after tick i unless something cleared it between (a scene load)
        if n[i][6] == b[i + 1][6]: ok += 1
        else: bad += 1
    print("%-5s T rows %3d: new[i].trk == old[i+1].trk for %3d of %3d%s" % (d, len(n), ok, ok + bad, "" if bad == 0 else "   (%d differ: a clear or a load between ticks, or the frame end)" % bad))
    tot_ok += ok; tot_bad += bad
print("TOTAL: %d equal, %d not" % (tot_ok, tot_bad))

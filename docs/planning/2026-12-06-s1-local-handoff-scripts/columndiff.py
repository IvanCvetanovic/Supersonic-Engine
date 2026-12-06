#!/usr/bin/env python3
"""usage: columndiff.py BASE_DIR NEW_DIR   (two kept corpus sets)
For every line K*: the trace compared row by row and column by column, the recording and the exit status compared byte for byte.
Prints, per line, how many T rows differ and in WHICH columns, and whether anything else differs. Exit 0 always (it reports)."""
import os, sys
base, new = sys.argv[1], sys.argv[2]
COLS = "T frame tick hash fixed wm trk ev dial".split()
def rows(path):
    return [l.rstrip("\n") for l in open(path, errors="replace")]
lines = sorted(d for d in os.listdir(new) if os.path.isdir(os.path.join(new, d)) and os.path.isdir(os.path.join(base, d)))
totals = {}
for d in lines:
    b = rows(os.path.join(base, d, "trace")); n = rows(os.path.join(new, d, "trace"))
    problems = []
    if len(b) != len(n): problems.append("row count %d vs %d" % (len(b), len(n)))
    cols = {}
    other = 0
    trows = 0
    for x, y in zip(b, n):
        if x == y: 
            if x.startswith("T "): trows += 1
            continue
        fx, fy = x.split(), y.split()
        if x.startswith("T ") and y.startswith("T ") and len(fx) == len(fy):
            trows += 1
            for i, (p, q) in enumerate(zip(fx, fy)):
                if p != q: cols[COLS[i] if i < len(COLS) else str(i)] = cols.get(COLS[i] if i < len(COLS) else str(i), 0) + 1
        else:
            other += 1
    rec = "same"
    for f in ("recording.replay", "exit"):
        pb, pn = os.path.join(base, d, f), os.path.join(new, d, f)
        if os.path.exists(pb) != os.path.exists(pn) or (os.path.exists(pb) and open(pb, "rb").read() != open(pn, "rb").read()):
            problems.append(f + " differs")
    desc = "trace rows %d (T rows %d)" % (len(n), trows)
    if cols: desc += "; T rows differing by column: " + ", ".join("%s %d" % kv for kv in sorted(cols.items()))
    if other: desc += "; OTHER non-T rows differing: %d" % other
    if problems: desc += "; " + "; ".join(problems)
    if not cols and not other and not problems: desc += "; identical"
    print("%-5s %s" % (d, desc))
    for c, k in cols.items(): totals[c] = totals.get(c, 0) + k
print("TOTAL T-row differences by column:", totals or "none")

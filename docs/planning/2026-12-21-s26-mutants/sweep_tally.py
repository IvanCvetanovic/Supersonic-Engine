#!/usr/bin/env python3
"""Reads sweep-round3.jsonl (the three passes of round 3's statement sweep, each line tagged `pass`) and prints what README-round3.md says: the statements, how many were alive after the first pass and
how many are alive after the last verdict for each (a later pass replaces an earlier verdict for the same statement), and the table by file.
usage: python3 sweep_tally.py [sweep-round3.jsonl]
"""
import collections
import json
import sys

path = sys.argv[1] if len(sys.argv) > 1 else "sweep-round3.jsonl"
rows = [json.loads(l) for l in open(path) if l.startswith("{")]
first = [r for r in rows if r["pass"] == 1]
final = {}
for r in rows:
    final[(r["file"], r["line"], r["text"])] = r["verdict"].split(":")[0]
print("statements:", len(final), "passes:", sorted({r["pass"] for r in rows}))
print("after the first pass:", dict(collections.Counter(r["verdict"].split(":")[0] for r in first)))
print("after the last verdict of each:", dict(collections.Counter(final.values())))
by_file = collections.defaultdict(collections.Counter)
for (f, _, _), v in final.items():
    by_file[f][v] += 1
for f in sorted(by_file):
    print("  %-40s %s" % (f, dict(by_file[f])))

#!/usr/bin/env python3
"""Writes docs/planning/2026-12-05-s5-mutants/README.md's table from the two result files and the spec.

usage: gen_readme.py <mutants.py> <first pass results.tsv> <rerun results.tsv> <out table.md>
"""
import sys

spec, first, rerun, out = sys.argv[1:5]
ns = {}
exec(open(spec).read(), ns)
mutants = ns["MUTANTS"]


def load(path):
    rows = {}
    try:
        for line in open(path):
            parts = line.rstrip("\n").split("\t")
            if len(parts) >= 4:
                rows[parts[0]] = parts
    except FileNotFoundError:
        pass
    return rows


one, two = load(first), load(rerun)
EQUIVALENT = {
    "P10": "equivalent: the entry can only name a pair with an inactive body in it, and an inactive body is not gathered, so the pair never reaches the broad phase; the line is kept for the list's own consistency",
}

lines = ["| Id | The defect | File | Result | Caught by |", "|---|---|---|---|---|"]
counts = {"CAUGHT": 0, "MISSED": 0, "EQUIVALENT": 0, "NOBUILD": 0, "ANCHOR": 0}
for m in mutants:
    i = m["id"]
    row = two.get(i) or one.get(i)
    note = ""
    if row is None:
        verdict, caught = "NOT RUN", ""
    else:
        verdict, caught = row[2], row[3]
    if i in EQUIVALENT:
        verdict, caught = "EQUIVALENT", EQUIVALENT[i]
    if verdict in counts:
        counts[verdict] += 1
    first_pass = one.get(i)
    if i in two and first_pass is not None and first_pass[2] != "CAUGHT":
        note = " (first pass: %s%s)" % (first_pass[2], "" if first_pass[2] != "NOBUILD" else ", the first spelling did not build under -Werror")
    lines.append("| %s | %s | `%s` | %s%s | %s |" % (i, m["name"].replace("-", " "), m["file"].replace("src/", ""), verdict, note, caught.replace("|", "/")[:230]))

with open(out, "w") as f:
    f.write("\n".join(lines) + "\n\n")
    f.write("%d mutants: %s.\n" % (len(mutants), ", ".join("%d %s" % (n, k) for k, n in counts.items() if n)))
print(counts)

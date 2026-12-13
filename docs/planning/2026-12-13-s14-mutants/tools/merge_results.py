#!/usr/bin/env python3
"""Merges the TSVs a mutation run writes (run_mutants.py: id, status, suite, "what | message | seconds") into one final table.

Usage: merge_results.py OUT_DIR_WITH_TSVS... > table.md   (files are read in the order given; a later result for the same id supersedes an earlier one,
except that a NO-MATCH or a BUILD-ERROR never supersedes a result that ran, and is the final answer only when nothing after it ran)

Statuses: KILLED (a gate failed on the defect), SURVIVED (every gate passed: a finding), BUILD-ERROR and NO-MATCH (the mutant never ran: its patch did not apply once, or did not compile).
"""
import sys


def read(path):
    rows = []
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.rstrip("\n")
            fields = line.split("\t")
            if len(fields) < 4 or not fields[0].startswith("s"):
                continue
            rest = fields[3].split(" | ")
            rows.append({"id": fields[0], "status": fields[1], "suite": fields[2], "what": rest[0], "msg": rest[1] if len(rest) > 1 else ""})
    return rows


def main(argv):
    final = {}
    order = []
    for path in argv:
        for row in read(path):
            old = final.get(row["id"])
            if row["id"] not in final:
                order.append(row["id"])
            if old is not None and row["status"] in ("NO-MATCH(0)", "NO-MATCH(2)", "BUILD-ERROR") and old["status"] in ("KILLED", "SURVIVED"):
                continue
            final[row["id"]] = dict(row, source=path)
    for ident in order:
        row = final[ident]
        sys.stdout.write("\t".join([ident, row["status"], row["suite"], row["what"], row["msg"]]) + "\n")


if __name__ == "__main__":
    main(sys.argv[1:])

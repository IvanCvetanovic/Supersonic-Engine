#!/usr/bin/env python3
"""usage: columndiff.py BASE_DIR NEW_DIR [--allow COLUMN[,COLUMN...]] [--subset] [--skip LINE[,LINE...]] [--expect-lines N]   (two kept corpus sets)

For every line K*: the trace compared row by row and column by column, the recording and the exit status compared byte for byte.
It prints, per line, how many T rows differ and in WHICH columns, and whether anything else differs, and it FAILS (exit 1) when anything outside what S1 meant to move
differs:
  * a T-row column other than the ones allowed (default `trk`, the tracker's column, which S1's tick order moves on purpose: `--allow trk`; `--allow none` allows nothing);
  * any non-T row of a trace, a recording or an exit status that differs, a different number of rows, a missing trace;
  * a line of the old set that the new one lacks (--subset allows it) or of the new one that the old lacks; --skip names lines that are not compared at all (the headless
    set's five windowed-only anchors, `--skip K17,K19a,K19b,K19c,K20`, which its host refuses with exit 2 where the windowed app goes on and exits 0);
  * --expect-lines N when given and not what was compared.
The first version of this script exited 0 whatever it found ("it reports"), so a handoff step that said "expect only trk" had nothing that could say it was not so.
Exit 0 only when every difference is in an allowed column; 2 for a usage error."""
import os, sys

COLS = "T frame tick hash fixed wm trk ev dial".split()


def rows(path):
    return [l.rstrip("\n") for l in open(path, errors="replace")]


def parse(argv):
    paths, allow, subset, expect, skip = [], {"trk"}, False, None, set()
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--subset":
            subset = True
        elif a == "--skip":
            if i + 1 >= len(argv):
                return None
            skip = set(argv[i + 1].split(","))
            i += 1
        elif a == "--allow":
            if i + 1 >= len(argv):
                return None
            allow = set() if argv[i + 1] == "none" else set(argv[i + 1].split(","))
            i += 1
        elif a == "--expect-lines":
            if i + 1 >= len(argv) or not argv[i + 1].isdigit():
                return None
            expect = int(argv[i + 1])
            i += 1
        elif a.startswith("--"):
            return None
        else:
            paths.append(a)
        i += 1
    return (paths, allow, subset, expect, skip) if len(paths) == 2 else None


def main(argv):
    parsed = parse(argv)
    if parsed is None:
        print(__doc__)
        return 2
    (base, new), allow, subset, expect, skip = parsed
    for path in (base, new):
        if not os.path.isdir(path):
            print("FAIL: %s is not a directory" % path)
            return 1
    base_dirs = {d for d in os.listdir(base) if os.path.isdir(os.path.join(base, d)) and d not in skip}
    new_dirs = {d for d in os.listdir(new) if os.path.isdir(os.path.join(new, d)) and d not in skip}
    failures = []
    for d in sorted(base_dirs - new_dirs):
        if not subset:
            failures.append("%s: a line of the old set that the new one lacks (--subset if that is meant)" % d)
    for d in sorted(new_dirs - base_dirs):
        failures.append("%s: a line of the new set that the old one lacks" % d)
    totals = {}
    compared = 0
    for d in sorted(base_dirs & new_dirs):
        pb, pn = os.path.join(base, d, "trace"), os.path.join(new, d, "trace")
        if not os.path.exists(pb) or not os.path.exists(pn):
            failures.append("%s: no trace in %s" % (d, "the old set" if not os.path.exists(pb) else "the new set"))
            continue
        b, n = rows(pb), rows(pn)
        problems = []
        if len(b) != len(n):
            problems.append("row count %d vs %d" % (len(b), len(n)))
        if not n:
            problems.append("an empty trace")
        cols = {}
        other = 0
        trows = 0
        for x, y in zip(b, n):
            if x == y:
                if x.startswith("T "):
                    trows += 1
                continue
            fx, fy = x.split(), y.split()
            if x.startswith("T ") and y.startswith("T ") and len(fx) == len(fy):
                trows += 1
                for i, (p, q) in enumerate(zip(fx, fy)):
                    if p != q:
                        name = COLS[i] if i < len(COLS) else str(i)
                        cols[name] = cols.get(name, 0) + 1
            else:
                other += 1
        for f in ("recording.replay", "exit"):
            fb, fn = os.path.join(base, d, f), os.path.join(new, d, f)
            if os.path.exists(fb) != os.path.exists(fn) or (os.path.exists(fb) and open(fb, "rb").read() != open(fn, "rb").read()):
                problems.append(f + " differs")
        desc = "trace rows %d (T rows %d)" % (len(n), trows)
        if cols:
            desc += "; T rows differing by column: " + ", ".join("%s %d" % kv for kv in sorted(cols.items()))
        if other:
            desc += "; OTHER non-T rows differing: %d" % other
        if problems:
            desc += "; " + "; ".join(problems)
        if not cols and not other and not problems:
            desc += "; identical"
        print("%-5s %s" % (d, desc))
        compared += 1
        for c, k in cols.items():
            totals[c] = totals.get(c, 0) + k
        outside = sorted(c for c in cols if c not in allow)
        if outside:
            failures.append("%s: a column that was not meant to move differs: %s" % (d, ", ".join(outside)))
        if other:
            failures.append("%s: %d rows other than T rows differ" % (d, other))
        for p in problems:
            failures.append("%s: %s" % (d, p))
    print("TOTAL T-row differences by column:", totals or "none", "over %d lines" % compared)
    if expect is not None and expect != compared:
        failures.append("%d lines compared, %d expected" % (compared, expect))
    if compared == 0:
        failures.append("nothing was compared")
    for failure in failures:
        print("FAIL: " + failure)
    if not failures:
        print("OK: nothing differs outside the allowed column(s): %s" % (", ".join(sorted(allow)) or "none"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

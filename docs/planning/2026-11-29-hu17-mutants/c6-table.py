#!/usr/bin/env python3
"""Summarises /home/user/hu17-base/evidence-c6/mutants/*/verdict.txt into a table: mutant | what caught it | the unit failures."""
import re, sys
from pathlib import Path
root = Path(sys.argv[1] if len(sys.argv) > 1 else "/home/user/hu17-base/evidence-c6/mutants")
rows = []
for d in sorted(root.iterdir()):
    v = d / 'verdict.txt'
    if not d.is_dir() or not v.exists():
        continue
    text = v.read_text()
    if text.strip() == 'BUILD-FAIL':
        rows.append((d.name, 'BUILD-FAIL', ''))
        continue
    caught = re.search(r'CAUGHT BY:(.*)', text)
    fails = re.findall(r'(test_\w+): (\d+) checks, (\d+) failures', text)
    detail = ' '.join(f"{n.replace('test_','')}={f}" for n, c, f in fails if f != '0')
    first = text.splitlines()[0]
    rows.append((d.name, (caught.group(1).strip() if caught else '?'), detail))
w = max(len(r[0]) for r in rows)
for name, caught, detail in rows:
    print(f"{name.ljust(w)}  {caught}  [{detail}]")
print(f"\n{len(rows)} mutants; caught by nothing: {sum(1 for r in rows if r[1] == 'NOTHING')}; build failures: {sum(1 for r in rows if r[1] == 'BUILD-FAIL')}")

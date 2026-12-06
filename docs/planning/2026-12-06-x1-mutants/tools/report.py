#!/usr/bin/env python3
"""Turn mut.py's results into the markdown table of the folder's README.

usage: report.py <results.json> <spec.json> > table.md
"""
import json, sys

results = {r['name']: r for r in json.load(open(sys.argv[1]))}
spec = {m['name']: m for m in json.load(open(sys.argv[2]))}
print('| Mutant | What it breaks | Caught by |')
print('|---|---|---|')
survivors = []
for name in sorted(spec):
    r = results.get(name)
    if r is None:
        continue
    if 'error' in r:
        print(f'| {name} | {spec[name]["desc"]} | NOT RUN: {r["error"][:80]} |')
        continue
    killed = {g: v for g, v in r['gates'].items() if v.startswith('KILLED')}
    if killed:
        parts = []
        for g, v in killed.items():
            text = v.replace('KILLED: ', '')
            parts.append(f'`{g}`: {text}')
        print(f'| {name} | {spec[name]["desc"]} | ' + '; '.join(parts) + ' |')
    else:
        survivors.append(name)
        print(f'| {name} | {spec[name]["desc"]} | **SURVIVED** every gate it was run through (' + ', '.join(r['gates']) + ') |')
print()
print(f'{len(spec)} mutants, {len(survivors)} survived: ' + (', '.join(survivors) if survivors else 'none'))

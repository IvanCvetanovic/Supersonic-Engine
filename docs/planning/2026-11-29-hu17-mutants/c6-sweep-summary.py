#!/usr/bin/env python3
"""Classifies the rows of c6-sweep.py's output. A statement is held by BEHAVIOUR when test_simdriver fails from an unmodified checkout (only a world or a
driver-only case can) or when ANY OTHER suite fails (test_launchoptions, test_hotreload and test_replay read no source); by SPELLING ALONE when only test_simdriver's
source-text read of the mutated tree fails; and by nothing otherwise. A run with no summary line (a hang stopped by the timeout, or a crash) counts as failing."""
import re, sys
rows = []
for f in sys.argv[1:]:
    for line in open(f):
        if line.startswith('src/'):
            rows.append(line.rstrip('\n'))
build = []; behaviour = []; text_only = []; nothing = []; nosummary = []
def failing(text):
    return any(int(x) > 0 for x in re.findall(r'(\d+) failures', text)) or 'no summary' in text
for r in rows:
    if 'BUILD-FAIL' in r:
        build.append(r); continue
    m = re.match(r'(\S+): mutated text in cwd: (.*?) \| behaviour only: (.*?)  (.*)$', r)
    if not m:
        nosummary.append(r); continue
    loc, mutated, beh, stmt = m.groups()
    suites = dict(re.findall(r'(test_\w+)\[(.*?)\](?= test_|$)', mutated))
    if not suites:
        nosummary.append(r); continue
    others_fail = any(failing(t) for n, t in suites.items() if n != 'test_simdriver')
    sim_text_fail = failing(suites.get('test_simdriver', ''))
    if failing(beh) or others_fail:
        behaviour.append(r)
    elif sim_text_fail:
        text_only.append(r)
    else:
        nothing.append(r)
print(f"{len(rows)} statements: {len(build)} do not build without the statement; of the {len(rows)-len(build)} that do, {len(behaviour)} fail a suite on BEHAVIOUR (test_simdriver from an unmodified checkout, or another suite), {len(text_only)} only on the source text, {len(nothing)} fail nothing, {len(nosummary)} unparsed")
for title, group in (("HELD BY SPELLING ALONE", text_only), ("FAIL NOTHING", nothing), ("UNPARSED", nosummary)):
    if group:
        print(f"\n== {title}")
        for r in group:
            m = re.match(r'(\S+): .*?  (\S.*)$', r)
            print(f"  {m.group(1)}  {m.group(2)[:150]}" if m else r[:200])

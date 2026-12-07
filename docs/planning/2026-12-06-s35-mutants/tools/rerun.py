# Runs the statements that survived the sweep (and any earlier rerun) again: `python3 rerun.py <pass number> [files...]`, with the same WT and OUT as sweep.py;
# ONLY=TileGrid.cpp:331,TiledImport.cpp:60 limits the pass to those statements (a test was written for them).
import sys, os, json, re
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sweep.py')).read()
src = src.rsplit('\nmain()', 1)[0]
exec(compile(src, 'sweep.py', 'exec'))

def final_survivors(tag, upto):
    status = {}
    texts = {}
    names = [tag] + ['%s-rerun%d' % (tag, i) for i in range(1, upto)]
    for name in names:
        path = '%s/%s.jsonl' % (OUT, name)
        if not os.path.exists(path): continue
        for l in open(path):
            r = json.loads(l); status[(r['a'], r['b'])] = r['status']; texts[(r['a'], r['b'])] = r['text']
    return [(a, b, texts[(a, b)]) for (a, b), s in sorted(status.items()) if s == 'SURVIVED']

n = int(sys.argv[1])
files = sys.argv[2:] or NEW_FILES + HEADERS_WITH_CODE + MODIFIED
for f in files:
    tag = os.path.basename(f).replace('.', '_')
    survivors = final_survivors(tag, n)
    if os.environ.get('ONLY'):
        keep = {int(x.split(':')[1]) for x in os.environ['ONLY'].split(',') if x.split(':')[0] == os.path.basename(f)}
        survivors = [s for s in survivors if s[0] in keep]
    print('%s: %d survivors to re-run (pass %d)' % (f, len(survivors), n), flush=True)
    run(f, survivors, '%s-rerun%d' % (tag, n))

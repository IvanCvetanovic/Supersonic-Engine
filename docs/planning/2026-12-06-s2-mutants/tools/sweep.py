#!/usr/bin/env python3
# Statement-deletion sweep: deletes one single-line statement at a time from a line range of a file in the scratch worktree, builds only the suites asked for, runs them, restores.
# usage: sweep.py WT OUT file first last suite[,suite...] tag [extra,build,targets]
# A suite that runs past two minutes is a hang and counts as a kill (a deleted statement can make a loop endless).
import subprocess, sys, os, re, time
WT, OUT, FILE, FIRST, LAST, SUITES, TAG = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), sys.argv[6].split(','), sys.argv[7]
EXTRA = sys.argv[8].split(',') if len(sys.argv) > 8 else []
os.makedirs(OUT, exist_ok=True)
path = os.path.join(WT, FILE)
def sh(cmd, timeout=1800):
    return subprocess.run(cmd, shell=True, cwd=WT, capture_output=True, text=True, timeout=timeout)
orig = open(path).read().split('\n')
cands = []
depth_skip = ('//', '#', '/*', '*', 'static_assert', 'using ', 'constexpr ', 'namespace', 'template', 'struct ', 'class ', 'enum ')
for i in range(FIRST - 1, min(LAST, len(orig))):
    line = orig[i]
    t = line.strip()
    if not t.endswith(';') or t.startswith(depth_skip): continue
    if t.startswith(('for (', 'while (', 'switch (', 'case ', 'default:')) and not t.startswith(('for (const', )): pass
    if t.count('(') != t.count(')') or t.count('{') != t.count('}'): continue   # a statement that spans lines
    if t.startswith(('break;', 'continue;', 'return;')) : pass
    cands.append(i)
print('# %s %s lines %d-%d: %d candidate statements; suites %s' % (TAG, FILE, FIRST, LAST, len(cands), ','.join(SUITES)), flush=True)
for i in cands:
    mutated = list(orig)
    removed = mutated[i]
    mutated[i] = ''
    open(path, 'w').write('\n'.join(mutated))
    t0 = time.time()
    b = sh('ninja -C build -j2 ' + ' '.join(SUITES + EXTRA), timeout=3000)
    if b.returncode != 0:
        print('%s:%d\tNOT-A-MUTANT (does not build)\t%s' % (TAG, i + 1, removed.strip()[:100]), flush=True)
        open(path, 'w').write('\n'.join(orig))
        continue
    failed = []; first = ''
    for suite in SUITES:
        try:
            r = sh('./build/tests/%s' % suite, timeout=120)
        except subprocess.TimeoutExpired:
            r = subprocess.CompletedProcess('', 124, 'FAIL hang\n\n(over two minutes: a hang)\n', '')
        if r.returncode != 0:
            failed.append(suite)
            if not first:
                lines = r.stdout.splitlines()
                for j, l in enumerate(lines):
                    if l.strip().startswith('FAIL ') and j + 2 < len(lines):
                        first = (lines[j + 2] if lines[j + 2].strip() else lines[j + 1]).strip()[:100]; break
                if not first: first = 'exit %d' % r.returncode
    print('%s:%d\t%s\t%s\t%s | %s | %ds' % (TAG, i + 1, 'KILLED' if failed else 'SURVIVED', ','.join(failed), removed.strip()[:100], first, time.time() - t0), flush=True)
    open(path, 'w').write('\n'.join(orig))
open(path, 'w').write('\n'.join(orig))

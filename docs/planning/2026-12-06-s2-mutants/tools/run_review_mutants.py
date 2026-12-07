#!/usr/bin/env python3
# (Harness of the S2 review pass mutants, run_mutants.py over mutants_review.py; paths and the worktree are the cloud box's: see sweeps.sh.) Applies each mutant of mutants.py to the scratch worktree, builds, runs the suites, restores. One line per mutant on stdout (TSV) and a patch per mutant in OUT/patches.
import subprocess, sys, os, time, json, difflib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
WT = sys.argv[1]
OUT = sys.argv[2]
ONLY = sys.argv[3].split(',') if len(sys.argv) > 3 and sys.argv[3] != 'all' else None
import mutants_review as mutants
SUITES = ['test_character', 'test_physics', 'test_contacts', 'test_determinism', 'test_serialize', 'test_undo', 'test_scripts', 'test_scriptabi', 'test_shapecast', 'test_replay']
TARGETS = SUITES + ['GameScripts']
os.makedirs(OUT + '/patches', exist_ok=True)

def sh(cmd, timeout=1800, cwd=WT):
    return subprocess.run(cmd, shell=True, cwd=cwd, capture_output=True, text=True, timeout=timeout)

def restore(path):
    # Back to what the file was when the run began (the tree under test carries uncommitted work: `git checkout` would put the last commit's text back, and a pass that had done that
    # ran its later mutants over old sources: the second pass of S2's harness did).
    open(os.path.join(WT, path), 'w').write(ORIGINAL[path])

ORIGINAL = {}
for mut in mutants.M:
    ORIGINAL.setdefault(mut['file'], open(os.path.join(WT, mut['file'])).read())

results = []
for mut in mutants.M:
    if ONLY and mut['id'] not in ONLY: continue
    path = os.path.join(WT, mut['file'])
    src = open(path).read()
    count = src.count(mut['old'])
    if count != 1:
        print('%s\tNO-MATCH(%d)\t\t%s' % (mut['id'], count, mut['what']), flush=True)
        continue
    mutated = src.replace(mut['old'], mut['new'], 1)
    open(path, 'w').write(mutated)
    # The patch is the mutation alone, against the file as the run began it (git diff would add every uncommitted line of the tree under test).
    patch = ''.join(difflib.unified_diff(src.splitlines(True), mutated.splitlines(True), 'a/' + mut['file'], 'b/' + mut['file'], n=3))
    open('%s/patches/%s.patch' % (OUT, mut['id']), 'w').write(patch)
    t0 = time.time()
    b = sh('ninja -C build -j2 ' + ' '.join(TARGETS), timeout=3000)
    if b.returncode != 0:
        err = [l for l in b.stdout.splitlines() if 'error' in l][:1]
        print('%s\tBUILD-ERROR\t\t%s | %s' % (mut['id'], mut['what'], err[0][-120:] if err else ''), flush=True)
        restore(mut['file'])
        continue
    failed = []
    first = ''
    for suite in SUITES:
        r = sh('./build/tests/%s' % suite, timeout=900)
        if r.returncode != 0:
            failed.append(suite)
            if not first:
                lines = r.stdout.splitlines()
                for i, l in enumerate(lines):
                    if l.strip().startswith('FAIL ') and i + 2 < len(lines):
                        first = '%s: %s' % (suite, (lines[i + 2] if lines[i+2].strip() else lines[i+1]).strip()[:110])
                        break
                if not first: first = '%s: exit %d' % (suite, r.returncode)
    status = 'KILLED' if failed else 'SURVIVED'
    print('%s\t%s\t%s\t%s | %s | %ds' % (mut['id'], status, ','.join(failed), mut['what'], first, time.time() - t0), flush=True)
    restore(mut['file'])

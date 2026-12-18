#!/usr/bin/env python3
"""One defect at a time against the scratch worktree /tmp/w3-mut-s17 (build dir build/).

usage: mutate.py <mutants.json> [id ...]
Each mutant: {id, file, old, new, what, first: [targets], rest: [targets]}.
It applies the edit (old must occur exactly once), writes the patch to the kept folder, builds `first`,
runs them through ctest; if none failed it builds and runs `rest`. Records the first suite that failed.
"""
import json, os, subprocess, sys, time

WT = '/tmp/w3-mut-s17'
BUILD = WT + '/build'
KEEP = '/home/user/w3c/docs/planning/2026-12-18-s17-mutants'
EVID = os.environ.get('MUTATE_EVID', '/home/user/w3-evidence/S17/mutants')
os.makedirs(KEEP, exist_ok=True)
os.makedirs(EVID, exist_ok=True)

def run(cmd, cwd, log=None, timeout=3000):
    p = subprocess.run(cmd, cwd=cwd, shell=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout)
    if log:
        with open(log, 'a') as f:
            f.write('$ ' + cmd + '\n' + p.stdout + '\n[exit %d]\n' % p.returncode)
    return p.returncode, p.stdout

def revert(path):
    run('git checkout -- ' + path, WT)

def tests_of(targets):
    return [t for t in targets if t.startswith('test_')]

def try_set(targets, log):
    rc, out = run('ninja -j2 ' + ' '.join(targets), BUILD, log)
    if rc != 0:
        return 'nobuild', None
    failed = None
    for t in tests_of(targets):
        rc, out = run('ctest -R "^%s$" --output-on-failure' % t, BUILD, log)
        if rc != 0:
            failed = failed or t
            # keep going so the log shows every suite that noticed
    return ('killed', failed) if failed else ('alive', None)

def main():
    spec = json.load(open(sys.argv[1]))
    only = set(sys.argv[2:])
    results = []
    for m in spec:
        if only and m['id'] not in only:
            continue
        log = '%s/%s.log' % (EVID, m['id'])
        open(log, 'w').close()
        path = WT + '/' + m['file']
        src = open(path).read()
        # one edit (old/new) or several at once (edits: [{old, new}, ...]); each old text must occur exactly once
        edits = m.get('edits') or [{'old': m['old'], 'new': m['new']}]
        bad = [e['old'][:40] for e in edits if src.count(e['old']) != 1]
        if bad:
            print('%s: old text does not occur exactly once: %s' % (m['id'], bad))
            results.append((m['id'], 'BAD-SPEC', ''))
            continue
        for e in edits:
            src = src.replace(e['old'], e['new'])
        open(path, 'w').write(src)
        rc, patch = run('git diff -- ' + m['file'], WT)
        open('%s/%s.patch' % (KEEP, m['id']), 'w').write(patch)
        t0 = time.time()
        state, who = try_set(m['first'], log)
        if state == 'alive' and m.get('rest'):
            state, who = try_set(m['rest'], log)
        revert(m['file'])
        verdict = {'killed': 'caught by ' + str(who), 'alive': 'SURVIVED', 'nobuild': 'DID NOT BUILD'}[state]
        print('%-34s %-28s %.0fs' % (m['id'], verdict, time.time() - t0), flush=True)
        results.append((m['id'], verdict, m['what']))
        with open(EVID + '/results.tsv', 'a') as f:
            f.write('%s\t%s\t%s\n' % (m['id'], verdict, m['what']))
    # rebuild the clean tree state is left to the caller

main()

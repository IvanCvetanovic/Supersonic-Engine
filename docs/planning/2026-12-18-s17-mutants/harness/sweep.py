#!/usr/bin/env python3
"""Statement sweep: delete one line (a complete statement) at a time from a range of a file in the scratch worktree.

usage: sweep.py <name> <file> <start> <end> <first targets comma> <rest targets comma>
A line is a candidate when its stripped text ends with ';' and does not start with '//' (a `for (;;)` header does not end with ';').
The line is replaced by an empty one (so numbers do not move). Build failure -> 'nobuild' (not a mutant). Results appended to
/home/user/w3-evidence/S17/sweep/<name>.tsv: line, verdict, text.
"""
import os, subprocess, sys, time

WT = '/tmp/w3-mut-s17'
BUILD = WT + '/build'
OUT = '/home/user/w3-evidence/S17/sweep'
os.makedirs(OUT, exist_ok=True)

def run(cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, shell=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=3000)
    return p.returncode, p.stdout

def attempt(targets):
    rc, out = run('ninja -j2 ' + ' '.join(targets), BUILD)
    if rc != 0:
        return 'nobuild', None
    for t in [x for x in targets if x.startswith('test_')]:
        rc, out = run('timeout -s KILL 90 build/tests/%s' % t, WT)
        if rc != 0:
            return 'killed', t
    return 'alive', None

def main():
    name, rel, start, end = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
    first = sys.argv[5].split(',')
    rest = [x for x in sys.argv[6].split(',') if x]
    path = WT + '/' + rel
    original = open(path).read()
    lines = original.split('\n')
    only_texts = None
    if os.environ.get('SWEEP_TEXTS'):
        only_texts = set(l.rstrip('\n') for l in open(os.environ['SWEEP_TEXTS']))
    res = open('%s/%s.tsv' % (OUT, name), 'w')
    counts = {'killed': 0, 'alive': 0, 'nobuild': 0}
    try:
        prev_terminal = True
        stmt_start = start
        for n in range(start, end + 1):
            text = lines[n - 1]
            s = text.strip()
            if s == '' or s.startswith('//') or s.startswith('*') or s.startswith('/*'):
                continue
            code = s.split('//')[0].rstrip()
            if prev_terminal:
                stmt_start = n
            prev_terminal = code.endswith((';', '{', '}', ':'))
            if not code.endswith(';'):
                continue
            shown_text = ' '.join(x.strip() for x in lines[stmt_start - 1:n])
            if only_texts is not None and shown_text not in only_texts:
                continue
            mutated = lines[:]
            for k in range(stmt_start, n + 1):
                mutated[k - 1] = ''
            open(path, 'w').write('\n'.join(mutated))
            state, who = attempt(first)
            if state == 'alive' and rest:
                state, who = attempt(rest)
            counts[state] += 1
            shown = ' '.join(x.strip() for x in lines[stmt_start - 1:n])
            res.write('%d-%d\t%s\t%s\t%s\n' % (stmt_start, n, state, who or '', shown))
            res.flush()
            print('%s:%d-%d %s %s' % (rel, stmt_start, n, state, who or ''), flush=True)
    finally:
        open(path, 'w').write(original)
        run('git checkout -- ' + rel, WT)
    print('SUMMARY %s %s' % (name, counts), flush=True)
    res.write('SUMMARY\t%s\t\t\n' % counts)

main()

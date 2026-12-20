#!/usr/bin/env python3
# Statement-deletion sweep: deletes one single-line statement at a time from a line range of a file in the scratch worktree, builds only the suites asked for, runs them, restores.
# usage: sweep.py WT OUT file first last suite[,suite...] tag [extra,build,targets]
# A suite that runs past two minutes is a hang and counts as a kill (a deleted statement can make a loop endless).
import subprocess, sys, os, re, time, signal
WT, OUT, FILE, FIRST, LAST, SUITES, TAG = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), sys.argv[6].split(','), sys.argv[7]
EXTRA = sys.argv[8].split(',') if len(sys.argv) > 8 else []
os.makedirs(OUT, exist_ok=True)
path = os.path.join(WT, FILE)

def run_group(cmd, timeout, cwd):
    # Own process group, and the whole group killed at the timeout: `subprocess.run(shell=True, timeout=)` kills the shell and leaves a test the shell started running, so a mutant
    # that made a suite loop forever left a process behind at full CPU for hours (the review pass of S18 found one, 3.5 CPU-hours old, and it was no mutant's: a harness's).
    # A hang is a timed out run: the caller decides what it counts as.
    proc = subprocess.Popen(cmd, shell=True, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    try:
        out, err = proc.communicate(timeout=timeout)
    except BaseException:   # the timeout, and also a Ctrl-C or a SIGTERM of the harness itself (the group is in a session of its own and would outlive it)
        try: os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError: pass
        try: proc.communicate(timeout=10)
        except Exception: pass
        raise
    return subprocess.CompletedProcess(cmd, proc.returncode, out, err)

def sh(cmd, timeout=1800):
    return run_group(cmd, timeout, WT)
orig = open(path).read().split('\n')
cands = []
depth_skip = ('//', '#', '/*', '*', 'static_assert', 'using ', 'constexpr ', 'namespace', 'template', 'struct ', 'class ', 'enum ')
# FIRST = 0 and LAST = 0 mean every line this card ADDED to the file: the hunks of `git diff -U0 <base> -- FILE` in the scratch worktree (BASE in the environment, default
# 1ff6593, the S13 tip the lane started S14 from), so the sweep is over the new statements and not over the lines they sit between.
if FIRST == 0 and LAST == 0:
    base = os.environ.get('SWEEP_BASE', '1ff6593')
    diff = sh('git diff -U0 %s -- %s' % (base, FILE)).stdout
    lines_added = []
    for m in re.finditer(r'^@@ -\S+ \+(\d+)(?:,(\d+))? @@', diff, re.M):
        start = int(m.group(1)); count = int(m.group(2)) if m.group(2) is not None else 1
        lines_added.extend(range(start - 1, start - 1 + count))
    scan = lines_added
else:
    scan = range(FIRST - 1, min(LAST, len(orig)))
for i in scan:
    line = orig[i]
    t = line.strip()
    if not t.endswith(';') or t.startswith(depth_skip): continue
    if t.startswith(('for (', 'while (', 'switch (', 'case ', 'default:')) and not t.startswith(('for (const', )): pass
    if t.count('(') != t.count(')') or t.count('{') != t.count('}'): continue   # a statement that spans lines
    if t.startswith(('break;', 'continue;', 'return;')) : pass
    cands.append(i)
if os.environ.get('SWEEP_ONLY'):   # a second tier: only these lines (the survivors of a cheap first tier), against the wider suites
    only = set(int(x) for x in os.environ['SWEEP_ONLY'].split(','))
    cands = [i for i in cands if (i + 1) in only]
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
    failed = []; noise = []; first = ''
    for suite in SUITES:
        try:
            r = sh(('SUPERSONIC_REQUIRE_DEVICE=1 xvfb-run -a ./build/tests/%s' if suite == 'test_device' else 'ulimit -v 3000000; ./build/tests/%s') % suite, timeout=int(os.environ.get('SWEEP_SUITE_LIMIT', '120')))   # X4: SWEEP_SUITE_LIMIT, seconds one suite may run before it is a hang (the job system's suites run in seconds, and a hang cost two minutes a mutant); a device suite runs under xvfb-run with SUPERSONIC_REQUIRE_DEVICE=1 and no address-space cap, as run_mutants.py runs it (without them it Skips, exits 0 and every mutant of it reads SURVIVED)
        except subprocess.TimeoutExpired:
            r = subprocess.CompletedProcess('', 124, 'FAIL hang\n\n(over two minutes: a hang)\n', '')
        if r.returncode not in (0, 77):   # 77 is a Skipped suite (test_simdriver with no plugin beside it in the scratch tree: its other checks ran and passed), and is no kill
            # A failure that is only the timing test of S4's getWorldPosition (a ratio of two wall-clock times, which fails under load whatever the mutant did) is not a kill:
            # three of the first tier's kills were that and nothing else, and were re-run (the README's "late" section).
            blocks = [' '.join(x.strip() for x in r.stdout.splitlines()[j:j + 3]) for j, l in enumerate(r.stdout.splitlines()) if l.strip().startswith('FAIL ')]
            if blocks and all('four times the depth' in b for b in blocks):
                noise.append(suite)
                continue
            failed.append(suite)
            if not first:
                lines = r.stdout.splitlines()
                for j, l in enumerate(lines):
                    if l.strip().startswith('FAIL ') and j + 2 < len(lines) and 'four times the depth' not in ' '.join(lines[j:j + 3]):
                        first = (lines[j + 2] if lines[j + 2].strip() else lines[j + 1]).strip()[:100]; break
                if not first: first = 'exit %d' % r.returncode
    if noise and not failed: first = 'only the timing test failed in ' + ','.join(noise) + ' (noise, not a kill)'
    print('%s:%d\t%s\t%s\t%s | %s | %ds' % (TAG, i + 1, 'KILLED' if failed else 'SURVIVED', ','.join(failed), removed.strip()[:100], first, time.time() - t0), flush=True)
    open(path, 'w').write('\n'.join(orig))
open(path, 'w').write('\n'.join(orig))

#!/usr/bin/env python3
# (MUTANTS_MODULE=mutants4 python3 run_mutants.py WT OUT [ids|all] runs the stage-4 list.) (Harness of the S13 mutants, from the S2 one: a mutant may name the suites that can see it, and the suites that need a device run under xvfb-run -a with SUPERSONIC_REQUIRE_DEVICE=1.) Applies each mutant of mutants.py to the scratch worktree, builds, runs the suites, restores. One line per mutant on stdout (TSV) and a patch per mutant in OUT/patches.
import subprocess, sys, os, time, json, difflib, signal, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
WT = sys.argv[1]
OUT = sys.argv[2]
ONLY = sys.argv[3].split(',') if len(sys.argv) > 3 and sys.argv[3] != 'all' else None
import importlib
mutants = importlib.import_module(os.environ.get('MUTANTS_MODULE', 'mutants'))   # mutants.py is stage 3's, mutants4.py stage 4's
SUITE_LIMIT = int(os.environ.get('MUTANTS_SUITE_LIMIT', '900'))   # seconds one suite may run before it is killed as a hang
SUITES = getattr(mutants, 'DEFAULT_SUITES', ['test_serialize', 'test_undo', 'test_assetdatabase', 'test_uilayer'])   # the default; a mutant of the renderer's store names test_gpupass
os.makedirs(OUT + '/patches', exist_ok=True)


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

def sh(cmd, timeout=1800, cwd=WT):
    return run_group(cmd, timeout, cwd)

def restore(path):
    # Back to what the file was when the run began (the tree under test carries uncommitted work: `git checkout` would put the last commit's text back, and a pass that had done that
    # ran its later mutants over old sources: the second pass of S2's harness did).
    open(os.path.join(WT, path), 'w').write(ORIGINAL[path])

ORIGINAL = {}
for mut in mutants.M:
    ORIGINAL.setdefault(mut['file'], open(os.path.join(WT, mut['file'])).read())

results = []
signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))   # a stopped run restores the tree too (the finally below), not only a finished one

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
    try:   # whatever happens to a mutant's run (a build that times out, a Ctrl-C, a SIGTERM), the tree is put back
        # The patch is the mutation alone, against the file as the run began it (git diff would add every uncommitted line of the tree under test).
        patch = ''.join(difflib.unified_diff(src.splitlines(True), mutated.splitlines(True), 'a/' + mut['file'], 'b/' + mut['file'], n=3))
        open('%s/patches/%s.patch' % (OUT, mut['id']), 'w').write(patch)
        t0 = time.time()
        suites = (os.environ['MUTANTS_SUITES'].split(',') if os.environ.get('MUTANTS_SUITES') else None) or mut.get('suites') or SUITES   # MUTANTS_SUITES: a re-run against other suites (the stage-3 event number is pinned by test_events, which stage 3's list did not hold)
        try:
            b = sh('ninja -C build -j2 ' + ' '.join(suites + (mut.get('build') or [])), timeout=3000)   # S18: a mutant of the sample plugin also builds the plugin, which the suites load but do not depend on
        except subprocess.TimeoutExpired:
            print('%s\tBUILD-ERROR\t\t%s | the build ran past 3000 s and was killed' % (mut['id'], mut['what']), flush=True)
            continue
        if b.returncode != 0:
            err = [l for l in b.stdout.splitlines() if 'error:' in l][:1]
            print('%s\tBUILD-ERROR\t\t%s | %s' % (mut['id'], mut['what'], err[0][-120:] if err else ''), flush=True)
            continue
        failed = []
        ats = []
        first = ''
        for suite in suites:
            try:
                r = sh(('SUPERSONIC_REQUIRE_DEVICE=1 xvfb-run -a ./build/tests/%s' if suite == 'test_device' else 'ulimit -v 3000000; ./build/tests/%s') % suite, timeout=SUITE_LIMIT)   # X4: a device suite runs under xvfb-run, with no address-space cap (lavapipe maps far more than 3 GB)
            except subprocess.TimeoutExpired:   # a mutant can make a loop endless: the group is killed, and a hang is a kill, as in sweep.py
                r = subprocess.CompletedProcess('', 124, 'FAIL hang\n\n(over %d seconds: a hang)\n' % SUITE_LIMIT, '')
            if r.returncode not in (0, 77):   # 77 is a Skipped suite (test_simdriver with no plugin beside it: its other checks ran and passed): not a kill
                failed.append(suite)
                at = re.findall(r'FAIL \S*?([A-Za-z0-9_]+\.cpp):(\d+)', r.stdout)   # which checks failed (the review pass of S19 reads which CASE caught a mutant)
                if at: ats.append('%s@%s' % (suite, ','.join(sorted(set(n for _, n in at), key=int)[:8])))
                if not first:
                    lines = r.stdout.splitlines()
                    for i, l in enumerate(lines):
                        if l.strip().startswith('FAIL ') and i + 2 < len(lines):
                            first = '%s: %s' % (suite, (lines[i + 2] if lines[i+2].strip() else lines[i+1]).strip()[:110])
                            break
                    if not first: first = '%s: exit %d' % (suite, r.returncode)
        status = 'KILLED' if failed else 'SURVIVED'
        print('%s\t%s\t%s\t%s | %s | at %s | %ds' % (mut['id'], status, ','.join(failed), mut['what'], first, ' '.join(ats), time.time() - t0), flush=True)
    finally:
        restore(mut['file'])

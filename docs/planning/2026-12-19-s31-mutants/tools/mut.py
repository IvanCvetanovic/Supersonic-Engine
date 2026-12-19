#!/usr/bin/env python3
"""S31 mutation harness. One mutant at a time in the scratch worktree: apply, rebuild what the file feeds, run the suites, restore.

  mut.py run  <specs.json> <out-dir>        specs: [{"id","file","old","new","what","mode"}]
  mut.py sweep <file> <mode> <out-dir> a-b [c d-e ...]   delete one line (or one range) at a time

mode "cpp": the file is a .cpp; ninja rebuilds its object and relinks test_assetwatcher.
mode "text": the file is read as text by test_simdriver (SupersonicApp.cpp's wiring): nothing is rebuilt and only test_simdriver is run.
mode "hdr": the file is a header; only test_assetwatcher.cpp.o is recompiled and linked against the library built from the unmutated tree
            (the library members the test pulls in do not use the mutated class: checked by nm in the README).
"""
import json, os, re, subprocess, sys, time

WT = os.environ.get('MUT_WT', '/tmp/w4-mut-s31')
BUILD = os.environ.get('MUT_BUILD', WT + '/build')
TESTS = ['test_assetwatcher', 'test_gameruntime', 'test_simdriver']


def sh(cmd, timeout=1800):
    return subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=timeout)


SAVED = {}


def mutate(path, new_text):
    """Remember what the file was (bytes and time) and write the mutant. The tree may hold uncommitted work, so nothing here uses git to put it back."""
    if path not in SAVED:
        SAVED[path] = (open(path, 'rb').read(), os.stat(path))
    open(path, 'w').write(new_text)


def reset():
    for path, (data, st) in list(SAVED.items()):
        open(path, 'wb').write(data)
        del SAVED[path]


def clean_library():
    """A cpp mutant's restore puts the source back and leaves its object in the library until the next build. A header mutant is linked against the library
    as it stands, so it must be rebuilt first (a stale mutant object fails the test for ITS reason, which the header mutant would be given credit for:
    found at S31's closing, when the first failing check of m60 to m80 turned out to be m52's)."""
    r = sh(f'ninja -C {BUILD} -j2 SupersonicCore')
    if r.returncode != 0:
        raise SystemExit('the library does not build: ' + r.stdout[-500:] + r.stderr[-500:])


TEST_OBJ = BUILD + '/tests/CMakeFiles/test_assetwatcher.dir/test_assetwatcher.cpp.o'


def restore(path, mode, stamp, extra_built):
    """Put the file back. A header mutant built only into the test object leaves the library as it was: give the header its old time and
    drop the test object, so that the next build is exact and does not rebuild the library for nothing."""
    reset()
    if mode == 'hdr' and not extra_built:
        os.utime(path, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        if os.path.exists(TEST_OBJ):
            os.remove(TEST_OBJ)


def build(mode, targets):
    if mode == 'hdr':
        r = sh(f'ninja -C {BUILD} -j2 tests/CMakeFiles/test_assetwatcher.dir/test_assetwatcher.cpp.o')
        if r.returncode != 0:
            return False, r.stdout[-2000:] + r.stderr[-2000:]
        link = sh(f'cd {BUILD} && ninja -t commands tests/test_assetwatcher | tail -1').stdout.strip()
        if link.startswith(': && '):
            link = link[5:]
        if link.endswith(' && :'):
            link = link[:-5]
        r = sh(f'cd {BUILD} && {link}')
        return r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]
    r = sh(f'ninja -C {BUILD} -j2 ' + ' '.join(targets))
    return r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]


def run_test(name):
    r = sh(f'cd {WT} && timeout 60 {BUILD}/tests/{name}')
    out = r.stdout + r.stderr
    m = re.findall(r'(\d+) checks, (\d+) failures', out)
    summary = f'{m[-1][1]} of {m[-1][0]}' if m else ('exit %d' % r.returncode)
    return r.returncode, summary, out


def one(spec, outdir, extra_suites):
    mid = spec['id']
    reset()
    if spec.get('mode', 'cpp') == 'hdr':
        clean_library()
    path = os.path.join(WT, spec['file'])
    stamp = os.stat(path)
    text = open(path).read()
    if text.count(spec['old']) != 1:
        return {'id': mid, 'verdict': 'SPEC ERROR: old text occurs %d times' % text.count(spec['old'])}
    mutated = text.replace(spec['old'], spec['new'])
    mutate(path, mutated)
    import difflib
    patch = ''.join(difflib.unified_diff(text.splitlines(True), mutated.splitlines(True), 'a/' + spec['file'], 'b/' + spec['file'], n=2))
    open(os.path.join(outdir, mid + '.patch'), 'w').write(patch)
    mode = spec.get('mode', 'cpp')
    if mode == 'text':
        # A statement test_simdriver reads as TEXT (SupersonicApp.cpp's wiring): nothing is rebuilt, the suite reads the mutated file as it runs.
        code, summary, out = run_test('test_simdriver')
        open(os.path.join(outdir, mid + '.log'), 'w').write(out[-6000:])
        reset()
        return {'id': mid, 'what': spec.get('what', ''), 'verdict': 'KILLED' if code != 0 else 'SURVIVED',
                'caught': ['test_simdriver (%s failures)' % summary] if code != 0 else []}
    ok, log = build(mode, ['test_assetwatcher'])
    if not ok:
        restore(path, mode, stamp, False)
        return {'id': mid, 'verdict': 'DOES NOT BUILD', 'detail': log[-600:]}
    code, summary, out = run_test('test_assetwatcher')
    open(os.path.join(outdir, mid + '.log'), 'w').write(out[-6000:])
    verdict = None
    caught = []
    if code != 0:
        caught.append('test_assetwatcher (%s failures)' % summary)
    result = {'id': mid, 'what': spec.get('what', ''), 'caught': caught}
    extra_built = False
    if not caught and extra_suites:
        extra_built = True
        ok, log = build('cpp', TESTS)
        if ok:
            for t in TESTS[1:]:
                c, s, o = run_test(t)
                if c != 0:
                    caught.append('%s (%s)' % (t, s))
        else:
            result['detail'] = 'extra suites did not build: ' + log[-300:]
    result['verdict'] = 'KILLED' if caught else 'SURVIVED'
    result['caught'] = caught
    restore(path, mode, stamp, extra_built)
    return result


def main():
    cmd = sys.argv[1]
    if cmd == 'run':
        specs = json.load(open(sys.argv[2]))
        outdir = sys.argv[3]
        os.makedirs(outdir, exist_ok=True)
        results = []
        only = os.environ.get('ONLY')
        for spec in specs:
            if only and spec['id'] not in only.split(','):
                continue
            t0 = time.time()
            res = one(spec, outdir, extra_suites=True)
            res['seconds'] = round(time.time() - t0)
            print(json.dumps(res), flush=True)
            results.append(res)
            json.dump(results, open(os.path.join(outdir, 'results.json'), 'w'), indent=1)
        # leave the tree as it was, rebuilt
        reset()
    elif cmd == 'sweep':
        file, mode, outdir = sys.argv[2], sys.argv[3], sys.argv[4]
        os.makedirs(outdir, exist_ok=True)
        ranges = []
        for a in sys.argv[5:]:
            lo, _, hi = a.partition('-')
            ranges.append((int(lo), int(hi or lo)))
        results = []
        for lo, hi in ranges:
            reset()
            if mode == 'hdr':
                clean_library()
            path = os.path.join(WT, file)
            stamp = os.stat(path)
            lines = open(path).read().split('\n')
            deleted = '\n'.join(lines[lo - 1:hi])
            for i in range(lo - 1, hi):
                lines[i] = ''
            mutate(path, '\n'.join(lines))
            sid = '%s:%d-%d' % (os.path.basename(file), lo, hi)
            t0 = time.time()
            extra_built = False
            ok, log = build(mode, ['test_assetwatcher'])
            if not ok:
                res = {'id': sid, 'deleted': deleted.strip(), 'verdict': 'DOES NOT BUILD'}
            else:
                code, summary, out = run_test('test_assetwatcher')
                caught = ['test_assetwatcher (%s)' % summary] if code != 0 else []
                if not caught:
                    extra_built = True
                    ok2, log2 = build('cpp', TESTS)
                    if ok2:
                        for t in TESTS[1:]:
                            c, s, o = run_test(t)
                            if c != 0:
                                caught.append('%s (%s)' % (t, s))
                res = {'id': sid, 'deleted': deleted.strip(), 'verdict': 'KILLED' if caught else 'SURVIVED', 'caught': caught}
            res['seconds'] = round(time.time() - t0)
            print(json.dumps(res), flush=True)
            results.append(res)
            json.dump(results, open(os.path.join(outdir, 'sweep-%s.json' % os.path.basename(file)), 'w'), indent=1)
            restore(path, mode, stamp, extra_built)


main()

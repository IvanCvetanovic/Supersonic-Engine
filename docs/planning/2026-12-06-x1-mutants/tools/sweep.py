#!/usr/bin/env python3
"""Statement-deletion sweep (X1's; adapted from S3's).

usage: sweep.py <label> <source file> <objname-in-link> <test source> <jobs> <ranges "a-b,c-d"> [--list]

For every statement of <source> inside the given 1-based line ranges, in turn: replace it with ';', compile the one
translation unit, link the test against it, run the test, and record KILLED (the test failed), SURVIVED (it passed) or
NOFIT (the mutant did not compile or did not link, so it is not a mutant).  Results go to <out>/<label>.tsv.
"""
import os, re, subprocess, sys, shutil, concurrent.futures, time

import tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
SP = os.environ.get('X1_SCRATCH', os.path.join(tempfile.gettempdir(), 'x1-mutants'))   # as mut.py's: a folder under the system's temp one; X1_SCRATCH moves it
R = os.environ.get('SWEEP_ROOT', os.path.abspath(os.path.join(HERE, '..', '..', '..', '..')))   # the checkout this file is in, or SWEEP_ROOT
B = os.environ.get('MUT_BUILD', R + '/build-bench')    # as mut.py's
OUT = SP + '/sweep/out'
os.makedirs(OUT, exist_ok=True)
DEFS = "-DGLFW_INCLUDE_NONE -DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DGLM_FORCE_RADIANS -DSUPERSONIC_AUDIO_ALSA=1 -DSUPERSONIC_PLATFORM_LINUX=1".split()
INC = [f'-I{R}/tests', f'-I{R}/src', f'-I{R}/third_party/glm', f'-I{R}/third_party/stb', f'-I{R}/third_party/tinygltf',
       f'-I{R}/third_party/imgui', f'-I{R}/third_party/imgui/backends', f'-I{R}/third_party/imguizmo', f'-I{R}/third_party/dr_libs',
       f'-I{R}/third_party/entt-3.13.2/src', f'-I{R}/third_party/VulkanMemoryAllocator-3.1.0/include', f'-I{R}/third_party/glfw-3.4/include']
FLAGS = ['-O1', '-std=c++20', '-ffp-contract=off', '-w']
LIBS = [f'{B}/libSupersonicCore.a', '/usr/lib/x86_64-linux-gnu/libvulkan.so', f'{B}/third_party/glfw-3.4/src/libglfw3.a',
        '-lrt', '-lm', '-ldl', '/usr/lib/x86_64-linux-gnu/libasound.so']

def parse_ranges(text):
    out = []
    for part in text.split(','):
        a, b = part.split('-')
        out.append((int(a), int(b)))
    return out

def statements(lines, ranges):
    """(start, end) 0-based inclusive line pairs of single statements in the ranges."""
    found = []
    def inside(i):
        return any(a - 1 <= i <= b - 1 for a, b in ranges)
    i = 0
    n = len(lines)
    while i < n:
        if not inside(i):
            i += 1
            continue
        text = lines[i].strip()
        if not text or text.startswith('//') or text.startswith('#') or text.startswith('/*') or text.startswith('*'):
            i += 1
            continue
        # accumulate a statement: until a line ends with ';' with balanced parens/brackets, or a line ends with '{' or '}'
        j = i
        depth = 0
        acc = ''
        while j < n:
            t = re.sub(r'//.*$', '', lines[j])
            t = re.sub(r'"(\\.|[^"\\])*"', '""', t)
            acc += t
            depth = acc.count('(') - acc.count(')') + acc.count('[') - acc.count(']')
            s = t.rstrip()
            if depth <= 0 and (s.endswith(';') or s.endswith('{') or s.endswith('}') or s.endswith(':')):
                break
            j += 1
        full = acc.strip()
        is_statement = full.endswith(';') and not full.startswith('for (') and not full.startswith('for(') \
            and not full.startswith('case ') and not full.startswith('default:') and '{' not in full.replace('{}', '').replace('{0.0f}', '')
        # declarations of functions/structs/enum members and braces-only lines are not statements
        if is_statement and not re.match(r'^(struct|class|enum|using|typedef|static_assert|constexpr)\b', full):
            found.append((i, j))
        i = j + 1
    return found

# The one case of test_scriptabi that measures time, and so fails on a loaded box with no mutant at all (it failed in 1 of 8 plain runs
# here at a load of 8). A statement whose deletion is "killed" ONLY by it is a survivor: the first version of this script counted any
# non-zero exit as a kill and so mis-scored the script-ABI glue (11 of its 23 "kills" had this case as their first failing check, and one of
# them was a survivor). A crash is still a kill however the timing case did.
TIMING_CASES = {'testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare'}

def owner_function(path, line):
    cur = None
    for i, l in enumerate(open(path).read().split('\n')):
        mm = re.match(r'^(?:static )?void (test\w+)\(\)', l)
        if i + 1 > line: break
        if mm: cur = mm.group(1)
    return cur

def run(cmd, timeout=600, env=None, cwd=None):
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=env, cwd=cwd)
    return p.returncode, p.stdout + p.stderr

def main():
    label, source, linkobj, test_src, jobs, ranges = sys.argv[1:7]
    list_only = '--list' in sys.argv
    jobs = int(jobs)
    ranges = parse_ranges(ranges)
    lines = open(source).read().split('\n')
    stmts = statements(lines, ranges)
    # SWEEP_FORCE="a-b,c-d": statements (1-based, inclusive lines) added by hand. The splitter above reads a call that opens a lambda ("ForEachTriangle(..., [&](...) {")
    # as one statement that holds a brace and so as no statement at all, and the bodies of such lambdas are code of its own; a forced statement is deleted as it stands
    # (one that does not compile is NOFIT, as any other).
    for a, b in (parse_ranges(os.environ['SWEEP_FORCE']) if os.environ.get('SWEEP_FORCE') else []):
        if (a - 1, b - 1) not in stmts:
            stmts.append((a - 1, b - 1))
    stmts.sort()
    only = os.environ.get('SWEEP_ONLY')
    if only:
        wanted = set(int(x) for x in only.split(','))
        stmts = [t for t in stmts if (t[0] + 1) in wanted]
    if list_only:
        for a, b in stmts:
            print(f'{a+1}-{b+1}\t{" ".join(l.strip() for l in lines[a:b+1])[:110]}')
        print(len(stmts), 'statements')
        return
    work = f'{OUT}/{label}'
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    # the test's other objects, built once
    base = {}
    def compile_obj(src, obj):
        rc, log = run(['g++'] + FLAGS + DEFS + INC + ['-c', src, '-o', obj])
        if rc != 0:
            print(log[:3000]); sys.exit(1)
    others = []
    test_obj = f'{work}/test.o'
    compile_obj(test_src, test_obj)
    # every other object that goes with the test, from the same root
    for extra in os.environ.get('SWEEP_EXTRA', '').split(','):
        if extra:
            o = f'{work}/' + os.path.basename(extra) + '.o'
            compile_obj(extra, o)
            others.append(o)
    # the unmutated twin of the mutated file is needed when the test links it from elsewhere
    results = []
    def one(idx_stmt):
        idx, (a, b) = idx_stmt
        d = f'{work}/m{idx}'
        os.makedirs(d, exist_ok=True)
        mutated = lines[:a] + ['/* deleted: ' + ' '.join(l.strip() for l in lines[a:b+1]).replace('*/', '* /') + ' */ ;'] + lines[b+1:]
        msrc = f'{d}/' + os.path.basename(source)
        open(msrc, 'w').write('\n'.join(mutated))
        # compile with the original directory as the include dir for relative includes
        rc, log = run(['g++'] + FLAGS + DEFS + INC + [f'-I{os.path.dirname(source)}', '-c', msrc, '-o', f'{d}/m.o'])
        if rc != 0:
            return (a + 1, b + 1, 'NOFIT-compile', '')
        exe = f'{d}/t'
        objs = [test_obj, f'{d}/m.o'] + others
        rc, log = run(['g++', '-o', exe] + objs + LIBS)
        if rc != 0:
            return (a + 1, b + 1, 'NOFIT-link', log[:200])
        try:
            rc, log = run([exe], timeout=int(os.environ.get('SWEEP_TIMEOUT', '240')), env={**os.environ, 'LC_ALL': 'C'}, cwd=R)
        except subprocess.TimeoutExpired:
            return (a + 1, b + 1, 'KILLED', 'timeout')
        shutil.rmtree(d, ignore_errors=True)
        if rc == 0:
            return (a + 1, b + 1, 'SURVIVED', '')
        lines_failed = [int(x) for x in re.findall(r'FAIL \S*test\w*\.cpp:(\d+)', log)]
        funcs = []
        for ln in lines_failed:
            f = owner_function(test_src, ln)
            if f and f not in funcs: funcs.append(f)
        real = [f for f in funcs if f not in TIMING_CASES]
        crashed = rc < 0 or rc > 1          # a signal or an abort: the suite did not end, which is a kill however the timing case did
        if funcs and not real and not crashed:
            return (a + 1, b + 1, 'SURVIVED', 'only a timing case failed: ' + ', '.join(funcs))
        what = ('crashed (exit %d)' % rc if crashed else '') + (', '.join(real[:3]) if real else ('exit %d' % rc if not crashed else ''))
        return (a + 1, b + 1, 'KILLED', what)
    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futs = {pool.submit(one, (i, s)): i for i, s in enumerate(stmts)}
        with open(f'{OUT}/{label}.tsv', 'w') as tsv:
            for f in concurrent.futures.as_completed(futs):
                r = f.result()
                a, b = r[0], r[1]
                text = ' '.join(l.strip() for l in lines[a-1:b])[:140]
                tsv.write(f'{a}-{b}\t{r[2]}\t{r[3]}\t{text}\n')
                tsv.flush()
                results.append(r)
    kill = sum(1 for r in results if r[2] == 'KILLED')
    surv = sum(1 for r in results if r[2] == 'SURVIVED')
    nofit = sum(1 for r in results if r[2].startswith('NOFIT'))
    print(f'{label}: {len(results)} statements: {kill} killed, {surv} survived, {nofit} not mutants (did not compile or link); {time.time()-t0:.0f}s')

main()

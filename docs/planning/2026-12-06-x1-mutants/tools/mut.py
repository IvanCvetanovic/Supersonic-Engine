#!/usr/bin/env python3
"""Mutation harness for X1 (adapted from S3's: same method, X1's sources and gates).
One deliberate defect at a time in a scratch copy of the new code, each run through the gates.

A mutant is (name, file, [(old, new)], description). The mutated translation unit is compiled alone and linked in front of the
pristine library with the gates' own objects; a gate that exits non-zero KILLED it and its first failing line says which case.
"""
import os, re, subprocess, sys, shutil, difflib, json, concurrent.futures, time

import tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
SP = os.environ.get('X1_SCRATCH', os.path.join(tempfile.gettempdir(), 'x1-mutants'))   # the harness's scratch directory: a folder under the system's temp one, not a session's; X1_SCRATCH moves it
R = os.environ.get('MUT_ROOT', os.path.abspath(os.path.join(HERE, '..', '..', '..', '..')))   # the sources the mutants are made from: the checkout this file is in (a scratch worktree), or MUT_ROOT
B = os.environ.get('MUT_BUILD', R + '/build-bench')    # the tree whose libSupersonicCore.a is linked behind the mutated unit (built from the same sources, SUPERSONIC_BUILD_BENCHMARKS on or off); MUT_BUILD names another
W = SP + '/mut/work'
os.makedirs(W, exist_ok=True)
DEFS = "-DGLFW_INCLUDE_NONE -DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DGLM_FORCE_RADIANS -DSUPERSONIC_AUDIO_ALSA=1 -DSUPERSONIC_PLATFORM_LINUX=1".split()
INC = [f'-I{R}/tests', f'-I{R}/src', f'-I{R}/third_party/glm', f'-I{R}/third_party/stb', f'-I{R}/third_party/tinygltf',
       f'-I{R}/third_party/imgui', f'-I{R}/third_party/imgui/backends', f'-I{R}/third_party/imguizmo', f'-I{R}/third_party/dr_libs',
       f'-I{R}/third_party/entt-3.13.2/src', f'-I{R}/third_party/VulkanMemoryAllocator-3.1.0/include', f'-I{R}/third_party/glfw-3.4/include']
FLAGS = ['-O1', '-std=c++20', '-ffp-contract=off', '-w']
LIBS = [f'{B}/libSupersonicCore.a', '/usr/lib/x86_64-linux-gnu/libvulkan.so', f'{B}/third_party/glfw-3.4/src/libglfw3.a',
        '-lrt', '-lm', '-ldl', '/usr/lib/x86_64-linux-gnu/libasound.so']

GATES = {   # gate name -> test source
    'test_shapecast': f'{R}/tests/test_shapecast.cpp',
    'test_heightfield': f'{R}/tests/test_heightfield.cpp',
    'test_scriptabi': f'{R}/tests/test_scriptabi.cpp',
    'test_queries': f'{R}/tests/test_queries.cpp',
    'test_sat': f'{R}/tests/test_sat.cpp',
    'test_convexhull': f'{R}/tests/test_convexhull.cpp',
    'test_physics': f'{R}/tests/test_physics.cpp',
}
SRC = {  # the translation units the mutants live in
    'ShapeSweep.cpp': f'{R}/src/core/ShapeSweep.cpp',
    'PhysicsQueries.cpp': f'{R}/src/core/PhysicsQueries.cpp',
    'ScriptEngine.cpp': f'{R}/src/core/ScriptEngine.cpp',
    'Heightfield.cpp': f'{R}/src/core/Heightfield.cpp',
    'CollisionSAT.cpp': f'{R}/src/core/CollisionSAT.cpp',
    'CollisionHull.cpp': f'{R}/src/core/CollisionHull.cpp',
}
EXTRA = {'PhysicsSystem.cpp': f'{R}/src/core/PhysicsSystem.cpp'}

def run(cmd, timeout=900, cwd=None):
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=cwd, env={**os.environ, 'LC_ALL': 'C'})
    return p.returncode, p.stdout + p.stderr

def compile_to(src, obj, extra_inc=()):
    rc, log = run(['g++'] + FLAGS + DEFS + INC + list(extra_inc) + ['-c', src, '-o', obj])
    if rc != 0:
        raise RuntimeError(log[:2000])

def prepare():
    for name, path in list(SRC.items()) + list(EXTRA.items()):
        compile_to(path, f'{W}/base_{name}.o')
    for name, path in GATES.items():
        compile_to(path, f'{W}/gate_{name}.o')

def owner_function(path, line):
    cur = None
    for i, l in enumerate(open(path).read().split('\n')):
        m = re.match(r'^(?:static )?(?:void|bool|int|float|uint64_t|ShapeRay|Placed|PhysicsSystem::\w+|QueryFilter|PhysicsShape|Hit|RayGeometry::Hit|glm::\w+)[\w:<>\*&\s]*\b(\w+)\(', l)
        mm = re.match(r'^(?:static )?void (test\w+)\(\)', l)
        if mm: m = mm
        if i + 1 > line: break
        if m: cur = m.group(1)
    return cur

def run_mutant(m):
    name, fname, edits, desc, gates = m
    d = f'{W}/{name}'
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    orig = open(SRC[fname]).read()
    text = orig
    for old, new in edits:
        if text.count(old) != 1:
            return dict(name=name, error=f'edit matches {text.count(old)} times: {old[:60]!r}')
        text = text.replace(old, new, 1)
    msrc = f'{d}/{fname}'
    open(msrc, 'w').write(text)
    patch = ''.join(difflib.unified_diff(orig.splitlines(True), text.splitlines(True),
                                          f'a/src/core/{fname}', f'b/src/core/{fname}', n=3))
    open(f'{d}/{name}.patch', 'w').write(patch)
    try:
        compile_to(msrc, f'{d}/m.o', [f'-I{os.path.dirname(SRC[fname])}'])
    except RuntimeError as e:
        return dict(name=name, error='did not compile: ' + str(e)[:300])
    out = dict(name=name, desc=desc, file=fname, gates={})
    for gate in gates:
        objs = [f'{W}/gate_{gate}.o']
        for n in SRC:
            objs.append(f'{d}/m.o' if n == fname else f'{W}/base_{n}.o')
        for n in EXTRA:
            objs.append(f'{W}/base_{n}.o')
        exe = f'{d}/{gate}'
        rc, log = run(['g++', '-o', exe] + objs + LIBS)
        if rc != 0:
            out['gates'][gate] = 'LINKFAIL ' + log[:200]
            continue
        try:
            rc, log = run([exe], timeout=300, cwd=R)
        except subprocess.TimeoutExpired:
            out['gates'][gate] = 'KILLED (timeout)'
            continue
        if rc == 0 or rc == 77:
            out['gates'][gate] = 'passed'
        else:
            fails = re.findall(r'FAIL \S*(test\w+)\.cpp:(\d+)', log)
            funcs = []
            for suite, line in fails:
                f = owner_function(GATES[gate] if gate in GATES else '', int(line))
                if f and f not in funcs: funcs.append(f)
            dis = re.findall(r'ORACLE DISAGREES \((\w+)\)', log)
            kinds = sorted(set(dis))
            real = [f for f in funcs if f != 'testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare']
            crashed = rc < 0 or rc > 1       # a signal (a null write) or an abort: the suite did not end, which is a kill however the timing case did
            if not real and not re.findall(r'ORACLE DISAGREES', log) and funcs and not crashed:
                out['gates'][gate] = 'passed (a timing case failed under load; not a kill)'
                continue
            funcs = real
            out['gates'][gate] = 'KILLED: ' + ', '.join(funcs[:4]) + (f' [oracle: {", ".join(kinds)}]' if kinds else '') + (f' ({len(fails)} failing checks)' if fails else f' (exit {rc})') + (f' [the suite crashed: exit {rc}]' if crashed else '')
    shutil.copy(f'{d}/{name}.patch', f'{W}/{name}.patch')
    return dict(out, patch=f'{name}.patch')

def main():
    spec = json.load(open(sys.argv[1]))
    only = set(sys.argv[3].split(',')) if len(sys.argv) > 3 and sys.argv[3] else None
    jobs = int(os.environ.get('MUT_JOBS', '2'))
    if not os.environ.get('MUT_SKIP_PREPARE'):
        prepare()
    mutants = [(m['name'], m['file'], [tuple(e) for e in m['edits']], m['desc'], m.get('gates', ['test_shapecast'])) for m in spec
               if not only or m['name'] in only]
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for r in pool.map(run_mutant, mutants):
            results.append(r)
            print(json.dumps(r), flush=True)
    json.dump(results, open(sys.argv[2], 'w'), indent=1)

main()

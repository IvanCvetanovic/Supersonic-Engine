#!/usr/bin/env python3
"""Statement-deletion sweep for the S12 review and fix pass (docs/planning/2026-12-13-s12-mutants/).

For each candidate line (a statement ADDED since <base> (the review pass: e3e0053), from `git diff <base>..HEAD -U0`, in the files listed below) the line is replaced by an
empty comment, the suites that can see the file are rebuilt and run, and the verdict is recorded:
  caught     a suite failed, crashed or timed out
  survived   every suite passed: noticed by nothing
  no-build   the file no longer compiled (the line was a declaration the heuristic mistook, or an unused variable under -Werror)
The worktree is restored after each one. Results are appended to the log (JSON lines) and a finished id is not run again, so the sweep resumes.

usage: sweep.py --tree /tmp/w1-mut-s12s --build /tmp/w1-mut-s12s/build --base e3e0053 --log sweep.jsonl [--only FILE] [--limit N] [--ids FILE]
"""
import argparse, json, os, re, subprocess, sys, time

SUITES = {
    'src/core/PadSlots.cpp': ['test_pads'],
    'src/core/PadRumble.cpp': ['test_pads'],
    'src/core/InputMap.cpp': ['test_inputmap', 'test_gameruntime', 'test_input'],
    'src/core/InputNames.cpp': ['test_inputmap', 'test_input'],
    'src/core/Input.cpp': ['test_input', 'test_pads', 'test_inputmap', 'test_replay', 'test_scripts'],
    'src/core/InputRecording.cpp': ['test_replay', 'test_input', 'test_pads'],
    'src/core/ScriptEngine.cpp': ['test_pads', 'test_scripts', 'test_scriptabi'],
    'src/core/PlayMode.cpp': ['test_pads'],
    'src/editor/InputMapPanel.cpp': ['test_inputmap'],
    'src/core/Json.hpp': ['test_json', 'test_inputmap'],
}

DECL = re.compile(r'^\s*(const\s+)?(static\s+)?(unsigned\s+)?(int|float|double|bool|auto|size_t|uint32_t|uint64_t|std::\w+(<[^;]*>)?|[A-Z]\w*(::\w+)*)\s+&?\*?\w+(\[[^\]]*\])?\s*(=|\{|;)')
def deletable(text):
    s = text.strip()
    if not s.endswith(';'): return False
    if s.startswith(('//', '*', '/*', '#', 'return', 'static_assert', 'using', 'typedef', 'case ', 'default:', 'for (', 'while (', 'switch')): return False
    if s in ('break;', 'continue;'): return True
    if s.startswith('}'): return False
    if DECL.match(text): return False           # a declaration: deleting it does not compile
    return bool(re.match(r'^(if\s*\(.*\)\s*)?(else\s+)?[\w:\.\->\*\[\]\(\)&+!~ ]+(=|\+=|-=|\*=|/=|\|=|&=|\^=|<<=|>>=|\+\+|--|\()', s)) or s.startswith(('++', '--'))

def added_lines(tree, base, path):
    out = subprocess.run(['git', '-C', tree, 'diff', '-U0', base + '..HEAD', '--', path], capture_output=True, text=True).stdout
    lines = []
    for m in re.finditer(r'^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@', out, re.M):
        start = int(m.group(1)); count = int(m.group(2)) if m.group(2) is not None else 1
        lines.extend(range(start, start + count))
    return lines

def run(cmd, cwd, timeout):
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout + r.stderr
    except subprocess.TimeoutExpired:
        return 124, 'timeout'

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tree', required=True); ap.add_argument('--build', required=True); ap.add_argument('--base', required=True)
    ap.add_argument('--log', required=True); ap.add_argument('--only'); ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--jobs', default='4'); ap.add_argument('--list', action='store_true')
    ap.add_argument('--ids', help='a file of ids (path:line, one per line): run only those, in this tree (S12 re-run of the survivors against the tests written for them)')
    a = ap.parse_args()
    done = set()
    if os.path.exists(a.log):
        for line in open(a.log):
            try: done.add(json.loads(line)['id'])
            except Exception: pass
    todo = []
    wanted = set(open(a.ids).read().split()) if a.ids else None
    for path in SUITES:
        if a.only and a.only not in path: continue
        full = os.path.join(a.tree, path)
        if not os.path.exists(full): continue
        src = open(full).read().split('\n')
        # The panel's DRAWING (from drawStick to the end of the file: ImGui calls whose effect is a picture) is looked at in a screenshot and
        # held by one headless frame, not by a sweep; its model functions above that marker are swept.
        drawing = next((i + 1 for i, l in enumerate(src) if path.endswith('InputMapPanel.cpp') and l.startswith('// One stick as a picture')), None)
        for n in added_lines(a.tree, a.base, path):
            if drawing is not None and n >= drawing: continue
            if wanted is not None and f'{path}:{n}' not in wanted: continue
            if 1 <= n <= len(src) and deletable(src[n - 1]):
                todo.append((path, n, src[n - 1]))
    if a.list:
        for path, n, text in todo: print(f'{path}:{n}: {text.strip()}')
        print(len(todo), 'candidates'); return
    ran = 0
    for path, n, text in todo:
        ident = f'{path}:{n}'
        if ident in done: continue
        if a.limit and ran >= a.limit: break
        full = os.path.join(a.tree, path)
        original = open(full).read()
        lines = original.split('\n')
        indent = re.match(r'\s*', lines[n - 1]).group(0)
        lines[n - 1] = indent + '/* S12 review sweep: statement deleted */'
        open(full, 'w').write('\n'.join(lines))
        started = time.time()
        verdict, why = 'survived', ''
        try:
            rc, out = run(['ninja', '-C', a.build, '-j' + a.jobs] + SUITES[path], a.tree, 900)
            if rc != 0:
                verdict, why = 'no-build', [l for l in out.split('\n') if 'error' in l][:2]
            else:
                for suite in SUITES[path]:
                    exe = os.path.join(a.build, 'tests', suite)
                    rc, out = run([exe], a.tree, 180)
                    if rc != 0:
                        verdict, why = 'caught', suite + (' (timeout)' if rc == 124 else '')
                        break
        finally:
            open(full, 'w').write(original)
        rec = {'id': ident, 'line': text.strip(), 'verdict': verdict, 'by': why, 'seconds': round(time.time() - started, 1)}
        with open(a.log, 'a') as f: f.write(json.dumps(rec) + '\n')
        print(json.dumps(rec), flush=True)
        ran += 1

main()

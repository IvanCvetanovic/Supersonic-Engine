# The statement-deletion sweep of the REVIEW PASS (13 December 2026), over the statements it added or changed (BASE is the closing commit of S11, 6cd87a8): the tool of 2026-12-12, with the files the pass touched.
# The statement-deletion sweep over every function S11 created or rewrote: each single statement (a line, or lines joined to the `;` at parenthesis depth 0) that S11 added is
# deleted in turn, the suites are built and run in stages (common.py), and the file is put back. Declarations, `return <value>;` before a closing brace, comments and braces are
# not candidates (deleting them is a compile error or undefined behaviour, which says nothing about the tests). `list` prints the candidates, `run` runs them (resuming a half-done
# file from its results). Only the lines S11 added are candidates, in the files it created whole and in the ones it changed.
#
#   WT=/tmp/w1-mut-s11s BASE=7afa92a OUT=<dir> python3 sweep.py list | run [files...]
#
import subprocess, sys, os, json, time, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import ROOT, sh, judge

BASE = os.environ.get('BASE', '6cd87a8')   # the fork point: a statement is a candidate when its lines are all lines S11 added after it
OUT = os.environ.get('OUT', '/tmp/s11r-sweep-out')

NEW_FILES = []   # no file of S11 is wholly new to this pass: only the lines it added or changed (a diff against BASE) are candidates
MODIFIED = ['src/core/AudioLedger.cpp', 'src/core/AudioClipInfo.cpp', 'src/core/AudioClip.cpp', 'src/core/AudioEngine.cpp', 'src/core/AudioSystem.cpp', 'third_party/stb/stb_vorbis.c']
HEADERS_WITH_CODE = []
# A per-file first line to sweep from (none for S11: the diff against the base already says which lines are S11's).
FROM_LINE = {}

DECL = re.compile(r'^(const\s+|constexpr\s+|static\s+|inline\s+)*(auto|float|int|uint32_t|uint8_t|uint64_t|size_t|bool|double|unsigned|char|glm::\w+|std::[\w:<>,\s]+?|[A-Z]\w*(::\w+)*(<[^>]*>)?)\s*[&*]*\s*(const\s*)?\w+\s*(=|\{|\(|\[|;)')
SKIP_START = ('//', '#', '}', '{', 'case ', 'default:', 'for ', 'for(', 'while ', 'while(', 'else', 'switch', 'namespace', 'template', 'struct ', 'class ', 'enum ',
              'public:', 'private:', 'using ', 'typedef', 'static_assert', 'constexpr', 'static ', 'inline ', 'extern', 'friend')

def added_lines(file):
    if file in NEW_FILES or file in HEADERS_WITH_CODE:
        n = sum(1 for _ in open(os.path.join(ROOT, file)))
        return set(range(1, n + 1))
    d = subprocess.run(['git', 'diff', '-U0', BASE, '--', file], cwd=ROOT, capture_output=True, text=True).stdout
    lines = set()
    floor = FROM_LINE.get(file, 0)
    for m in re.finditer(r'^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@', d, re.M):
        start = int(m.group(1)); count = int(m.group(2)) if m.group(2) is not None else 1
        lines.update(x for x in range(start, start + count) if x >= floor)
    return lines

def strip_comment_and_strings(line):
    out = []; i = 0; instr = None
    while i < len(line):
        c = line[i]
        if instr:
            if c == '\\': i += 2; continue
            if c == instr: instr = None
            i += 1; continue
        if c in '"\'': instr = c; i += 1; continue
        if line.startswith('//', i): break
        out.append(c); i += 1
    return ''.join(out)

def candidates(file):
    path = os.path.join(ROOT, file)
    src = open(path).read().split('\n')
    added = added_lines(file)
    in_block_comment = False
    cands = []
    i = 0
    n = len(src)
    while i < n:
        raw = src[i]
        s = raw.strip()
        if in_block_comment:
            if '*/' in s: in_block_comment = False
            i += 1; continue
        if s.startswith('/*'):
            if '*/' not in s: in_block_comment = True
            i += 1; continue
        if not s or s.startswith(SKIP_START):
            i += 1; continue
        if (i + 1) not in added:
            i += 1; continue
        code = strip_comment_and_strings(raw).rstrip()
        # accumulate a statement: paren and bracket depth back to zero, ending in ';'
        depth = code.count('(') - code.count(')') + code.count('[') - code.count(']')
        j = i
        text = code
        while (depth > 0 or not text.rstrip().endswith(';')) and j + 1 < n and j - i < 12:
            if depth == 0 and (text.rstrip().endswith('{') or text.rstrip().endswith('}') or text.rstrip().endswith(',')): break
            j += 1
            nxt = strip_comment_and_strings(src[j]).rstrip()
            text += ' ' + nxt.strip()
            depth += nxt.count('(') - nxt.count(')') + nxt.count('[') - nxt.count(']')
        t = text.strip()
        ok = t.endswith(';') and depth == 0
        if ok and all((k + 1) in added for k in range(i, j + 1)):
            head = t
            is_decl = bool(DECL.match(head)) and not head.startswith(('return', 'if', 'else', 'break', 'continue', 'delete', 'throw', 'co_'))
            # a declaration with a call such as `foo(x);` looks like `Foo bar(` only when it has a type then a name; a plain call has no space before '('
            if re.match(r'^[\w:\.\->\[\]]+\s*\(', head) and not re.match(r'^(const|auto|float|int|bool|uint\w*|size_t|glm::\w+)\b', head):
                is_decl = False
            if re.match(r'^[\w:]+(<[^;]*?>)?\s*[&*]*\s*\w+\s*(=|\{|;|\()', head) and not re.match(r'^(return|if|else|break|continue|delete|throw)\b', head) and not re.match(r'^[\w:\.\->\[\]]+\s*(\(|=|\+=|-=|\*=|/=|\+\+|--)', head):
                is_decl = True
            if re.match(r'^(const|auto|float|int|bool|uint\w*|size_t|glm::\w+|double|unsigned)\b', head): is_decl = True
            # a final return before a closing brace is not a statement whose deletion means anything (falls off the end)
            final_return = False
            if head.startswith('return') and not head.startswith('return;'):
                k = j + 1
                while k < n and not src[k].strip(): k += 1
                if k < n and src[k].strip() in ('}', '};', '});', '})'):
                    final_return = True
            if not is_decl and not final_return:
                cands.append((i + 1, j + 1, t))
        i = j + 1 if ok else i + 1
    return cands

def sh(cmd, timeout=3000):
    p = subprocess.run(cmd, shell=True, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr

def run(file, cands, tag):
    path = os.path.join(ROOT, file)
    orig = open(path).read()
    lines = orig.split('\n')
    results_path = '%s/%s.jsonl' % (OUT, tag)
    done = set()
    if os.path.exists(results_path):
        for l in open(results_path):
            r = json.loads(l); done.add((r['a'], r['b']))
    for (a, b, text) in cands:
        if (a, b) in done: continue
        mutated = lines[:a - 1] + [''] * (b - a + 1) + lines[b:]
        open(path, 'w').write('\n'.join(mutated))
        t0 = time.time()
        status, failing = judge(file, 60)
        r = {'file': file, 'a': a, 'b': b, 'text': text[:200], 'status': status, 'failing': failing, 'seconds': int(time.time() - t0)}
        with open(results_path, 'a') as f: f.write(json.dumps(r) + '\n')
        print('%s:%d-%d %s %s | %s' % (file, a, b, status, ','.join(failing), text[:90]), flush=True)
        open(path, 'w').write(orig)
    open(path, 'w').write(orig)

def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ''
    if mode not in ('list', 'run'):
        sys.exit('usage: sweep.py list|run [files...]   (an unknown word used to start a run, in the middle of another one)')
    files = sys.argv[2:] if len(sys.argv) > 2 else NEW_FILES + HEADERS_WITH_CODE + MODIFIED
    os.makedirs(OUT, exist_ok=True)
    for f in files:
        c = candidates(f)
        tag = os.path.basename(f).replace('.', '_')
        if mode == 'list':
            print('%s: %d candidates' % (f, len(c)))
            if os.environ.get('SHOW'):
                for a, b, t in c: print('   %d-%d %s' % (a, b, t[:110]))
        else:
            run(f, c, tag)
main()

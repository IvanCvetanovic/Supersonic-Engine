#!/usr/bin/env python3
"""Print the ranges (a-b) of whole statements of a C++ file that a sweep may delete one at a time: single or multi-line statements ending in ';'
with balanced () and {} , outside comments, macros and declarations that cannot be deleted. Output: space separated ranges."""
import re, sys
path = sys.argv[1]
lo = int(sys.argv[2]) if len(sys.argv) > 2 else 1
hi = int(sys.argv[3]) if len(sys.argv) > 3 else 10**9
lines = open(path).read().split('\n')
out = []
i = 0
in_block = False
n = len(lines)
SKIP_PREFIX = ('//', '#', 'namespace', 'struct', 'class', 'template', 'public:', 'private:', 'protected:', 'using ', 'typedef', 'static_assert', 'enum', 'return;', 'break;', 'continue;', 'friend', 'virtual', 'explicit', 'inline ', 'constexpr ', 'static constexpr', 'const ', 'static const', 'extern', '[[', 'case ', 'default:')
while i < n:
    s = lines[i].strip()
    ln = i + 1
    if in_block:
        if '*/' in s: in_block = False
        i += 1; continue
    if s.startswith('/*'):
        if '*/' not in s: in_block = True
        i += 1; continue
    if not s or s.startswith(SKIP_PREFIX) or s.endswith('\\') or s in ('{', '}', '};') or s.startswith('}') or s.endswith('{') or s.endswith(':'):
        i += 1; continue
    if ln < lo or ln > hi:
        i += 1; continue
    # accumulate to a ';'
    acc = s
    j = i
    while not (acc.endswith(';') and acc.count('(') == acc.count(')') and acc.count('{') == acc.count('}')) and j + 1 < n and j - i < 12:
        j += 1
        nxt = lines[j].strip()
        if nxt.startswith('//'):
            continue
        acc += ' ' + nxt
    if acc.endswith(';') and acc.count('(') == acc.count(')') and acc.count('{') == acc.count('}'):
        # a declaration with no effect to delete (member declarations at class scope are caught by the build, not skipped here)
        out.append('%d-%d' % (i + 1, j + 1) if j > i else str(i + 1))
        i = j + 1
    else:
        i += 1
print(' '.join(out))

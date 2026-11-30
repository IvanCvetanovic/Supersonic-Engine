#!/usr/bin/env python3
"""The mutants of C8's one gate, the tick's step names (tools/verify-tick-steps.sh, run by `tools/check.sh docs`).

    python3 -I c8-make-mutants.py <worktree> <folder>

<worktree> is a clean checkout of the commit under test (a `git worktree add --detach`); each edit is asserted to apply exactly once and the diff is written to <folder>.
Nine patches, each a way for the table of ARCHITECTURE.md 8f and the driver's source to stop saying the same thing (D1 to D5 were the first gate's; D6 to D9 are the four
holes the C8 review found in it, which the first gate passed and the fixed one fails):

  c8-D1  the SOURCE moves the scripts statement above the layers' (an edit a card about the tick makes on purpose, made here without the table)
  c8-D2  the TABLE loses the tracker's row
  c8-D3  the SOURCE renames the statement the `input-end` row quotes
  c8-D4  the SOURCE gains a second `m_p.pacer.EndTick();` in the tick, so the `pace` row's statement names two lines and so neither
  c8-D5  the TABLE has the layers' row and the tracker's swapped
  c8-D6  the SOURCE disables `Input::EndReplayedTick();` in a block comment
  c8-D7  the SOURCE replaces that statement and leaves it in a trailing comment
  c8-D8  the SOURCE disables `ScriptEngine::ApplyPendingCommands(...)` with #if 0
  c8-D9  the SOURCE gains a twenty-first step (a statement between two steps) that no row quotes
"""
import os, subprocess, sys

wt, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
os.makedirs(out, exist_ok=True)
SRC = 'src/core/SimulationDriver.cpp'
ARCH = 'ARCHITECTURE.md'

def sh(*a):
    return subprocess.run(a, cwd=wt, check=True, capture_output=True, text=True).stdout

def rd(p):
    return open(os.path.join(wt, p)).read()

def wr(p, s):
    open(os.path.join(wt, p), 'w').write(s)

def reset():
    sh('git', 'checkout', '-q', '--', '.')

def once(path, old, new):
    s = rd(path)
    assert s.count(old) == 1, (path, old, s.count(old))
    wr(path, s.replace(old, new))

def emit(name):
    d = sh('git', 'diff')
    assert d, name
    open(os.path.join(out, name), 'w').write(d)
    reset()
    print(name, len(d), 'bytes')

reset()

# D1: `scripts` moved above `layers`.
scripts = '        if (tickPlan.runScripts) { SUPERSONIC_PROFILE(Scripts); ScriptEngine::Update(m_p.registry, gameTick); }\n'
layers = '        {\n            SUPERSONIC_PROFILE(GameLayers);\n            m_p.layers.FixedUpdate(m_p.registry, gameTick);\n        }\n'
once(SRC, scripts, '')
once(SRC, layers, scripts + layers)
emit('c8-D1-the-source-moves-scripts-above-layers.patch')

# D2: the tracker's row deleted.
s = rd(ARCH)
rows = [l for l in s.split('\n') if l.startswith('| `tracker` |')]
assert len(rows) == 1
once(ARCH, rows[0] + '\n', '')
emit('c8-D2-the-table-loses-the-tracker-row.patch')

# D3: the statement of `input-end` renamed.
once(SRC, '        Input::EndReplayedTick();\n', '        Input::EndReplayedTickNow();\n')
emit('c8-D3-the-source-renames-an-anchored-statement.patch')

# D4: a second pacer EndTick in the tick.
once(SRC, '        m_p.pacer.EndTick();\n', '        m_p.pacer.EndTick();\n        m_p.pacer.EndTick();\n')
emit('c8-D4-the-source-repeats-an-anchored-statement.patch')

# D5: the rows of `layers` and `tracker` swapped in the table.
s = rd(ARCH)
lines = s.split('\n')
il = [i for i, l in enumerate(lines) if l.startswith('| `layers` |')]
it = [i for i, l in enumerate(lines) if l.startswith('| `tracker` |')]
assert len(il) == 1 and len(it) == 1
lines[il[0]], lines[it[0]] = lines[it[0]], lines[il[0]]
wr(ARCH, '\n'.join(lines))
emit('c8-D5-the-table-swaps-two-rows.patch')

# D6: a step disabled with a block comment (the first gate read only whole-line // comments).
once(SRC, '        Input::EndReplayedTick();\n', '        /* Input::EndReplayedTick(); */\n')
emit('c8-D6-the-source-disables-a-step-in-a-block-comment.patch')

# D7: the statement replaced and left in a trailing comment.
once(SRC, '        Input::EndReplayedTick();\n', '        Input::EndReplayedTickNow(); // Input::EndReplayedTick();\n')
emit('c8-D7-the-source-leaves-a-statement-in-a-trailing-comment.patch')

# D8: a step disabled with #if 0.
once(SRC, '        ScriptEngine::ApplyPendingCommands(m_p.registry);\n',
     '#if 0\n        ScriptEngine::ApplyPendingCommands(m_p.registry);\n#endif\n')
emit('c8-D8-the-source-disables-a-step-with-if-0.patch')

# D9: a twenty-first step between two steps, with no row.
once(SRC, '        m_p.pacer.EndTick();\n', '        NewSystem::Update(m_p.registry, gameTick);\n        m_p.pacer.EndTick();\n')
emit('c8-D9-the-source-gains-a-step-no-row-quotes.patch')

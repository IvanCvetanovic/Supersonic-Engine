#!/usr/bin/env python3
"""A statement-deletion sweep of the functions HU17's C4 created, in the shape of c3-sweep.py (which sweeps SimulationDriver::Simulate).

Every single-line statement of each named function is removed in turn (replaced by a comment), `test_simdriver` and `test_debugdraw` are
rebuilt and run twice, and one line per statement is written: once with the MUTATED text in the working directory (the source-text cases read it,
so every removal fails one of them) and once from an UNMODIFIED checkout (BEHAVIOUR ONLY: the same binaries, so only a world or a driver-only case
can fail). A statement whose removal does not compile is recorded as BUILD-FAIL; a run with no summary line (a hang stopped by the timeout, or a
crash) is recorded as such. The scratch worktree is restored at the end.

A statement here is a line that ends in `;` or in `}` and is not a bare brace or a comment: C4's functions are short, and several are one-line
scopes (`{ SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_p.registry); }`) or a one-line `if (...) return;`. Multi-line
conditions (an `if (a || b || c) {` over three lines) are not deleted by this tool: they are mutated by hand, and kept as patches beside it.

usage: c4-sweep.py <scratch worktree> <unmodified checkout> <out file> [--targets FILE:Signature,FILE:Signature,...] [--only FILE:LINE]
  <scratch worktree>   a git worktree of the commit under test with a configured, built tree in `build/` (Ninja, Release,
                       -DSUPERSONIC_WERROR=ON); the swept files of it are edited and `git checkout`ed
  <unmodified checkout> a checkout of the same commit whose sources are not edited (the working directory of the behaviour-only run)
  --targets            where to look: `FILE:Prefix`, the file relative to the worktree and the first characters of the line that opens the function
                       (the default is the six phases of SimulationDriver.cpp, ClearContactViews and RunFrame, and PublishVirtualViewport of
                       ViewportInfo.hpp). The function ends at the next line that begins with `}` in column zero.
  --only FILE:LINE     only the statement on that line of that file (to try the tool)
About 25 s a statement; never run it in the working tree, and never on a tree you want to keep.
"""
import subprocess
import sys
from pathlib import Path

DEFAULT_TARGETS = ",".join([
    "src/core/SimulationDriver.cpp:void SimulationDriver::PreSimulate(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::Interpolate(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::UpdateLayers(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::ResolveWorldTransforms(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::ApplyPendingSceneLoad(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::CloseFrameInput(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::ClearContactViews(",
    "src/core/SimulationDriver.cpp:void SimulationDriver::RunFrame(",
    "src/core/ViewportInfo.hpp:inline void PublishVirtualViewport(",
])


def sh(cmd, cwd, timeout=900):
    return subprocess.run(cmd, shell=True, cwd=str(cwd), capture_output=True, text=True, timeout=timeout)


def summary(binary, cwd, name):
    result = sh(f"timeout 300 {binary} 2>&1 | grep -E '^{name}:'; true", cwd)
    return result.stdout.strip() or "no summary (crash or timeout)"


def statements(lines, prefix):
    begin = next((i for i, l in enumerate(lines) if l.startswith(prefix)), None)
    if begin is None:
        return []
    end = next(i for i in range(begin + 1, len(lines)) if lines[i].startswith("}"))
    found = []
    for i in range(begin + 1, end):
        text = lines[i].strip()
        if not text or text.startswith("//") or text in ("{", "}", "} else {", "else {"):
            continue
        if text.endswith(";") or text.endswith("}"):
            found.append(i)
    return found


def main(argv):
    if len(argv) < 4:
        sys.exit(__doc__)
    worktree = Path(argv[1]).resolve()
    clean = Path(argv[2]).resolve()
    out_path = argv[3]
    targets = DEFAULT_TARGETS
    only = None
    rest = argv[4:]
    while rest:
        if rest[0] == "--targets":
            targets = rest[1]
            rest = rest[2:]
        elif rest[0] == "--only":
            only = rest[1]
            rest = rest[2:]
        else:
            sys.exit(__doc__)
    suites = {"test_simdriver": worktree / "build/tests/test_simdriver", "test_debugdraw": worktree / "build/tests/test_debugdraw"}
    originals = {}
    plan = []  # (file, line index, statement text)
    for target in targets.split(","):
        file_name, prefix = target.split(":", 1)
        path = worktree / file_name
        if file_name not in originals:
            originals[file_name] = path.read_text()
        lines = originals[file_name].split("\n")
        for i in statements(lines, prefix):
            if only is not None and only != f"{file_name}:{i + 1}":
                continue
            plan.append((file_name, i, lines[i].strip(), prefix))
    try:
        with open(out_path, "w") as out:
            out.write(f"{len(plan)} single-line statement(s) in {len(set(p[3] for p in plan))} function(s)\n")
            for file_name, i, statement, prefix in plan:
                lines = originals[file_name].split("\n")
                indent = lines[i][: len(lines[i]) - len(lines[i].lstrip())]
                (worktree / file_name).write_text("\n".join(lines[:i] + [indent + "// (statement removed by the sweep)"] + lines[i + 1:]))
                built = sh("cmake --build build --parallel 4 --target test_simdriver test_debugdraw > /dev/null 2>&1; echo $?", worktree)
                if built.stdout.strip() != "0":
                    out.write(f"{file_name}:{i + 1}: BUILD-FAIL  {statement}\n")
                else:
                    mutated = " ".join(f"{n}[{summary(b, worktree, n)}]" for n, b in suites.items())
                    behaviour = " ".join(f"{n}[{summary(b, clean, n)}]" for n, b in suites.items())
                    out.write(f"{file_name}:{i + 1}: mutated text in cwd: {mutated} | behaviour only: {behaviour}  {statement}\n")
                out.flush()
                (worktree / file_name).write_text(originals[file_name])
    finally:
        for file_name, text in originals.items():
            (worktree / file_name).write_text(text)
        sh("git checkout -q -- src", worktree)


if __name__ == "__main__":
    main(sys.argv)

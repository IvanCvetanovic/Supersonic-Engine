#!/usr/bin/env python3
"""A statement-deletion sweep of SimulationDriver::Simulate, as C3's fix pass ran it (the README beside this file says what it found).

Every single-line statement of the function is removed in turn (replaced by a comment), `test_simdriver` and `test_debugdraw` are rebuilt and
run twice, and one line per statement is written: once with the MUTATED text in the working directory (the source-text cases read it, so
every removal fails one of them) and once from an UNMODIFIED checkout (BEHAVIOUR ONLY: the same binaries, so only a world or a driver-only
case can fail). A statement whose removal does not compile is recorded as BUILD-FAIL; a run with no summary line (a hang stopped by the
timeout, or a crash) is recorded as such. The scratch worktree is restored at the end.

usage: c3-sweep.py <scratch worktree> <unmodified checkout> <out file> [--line N]
  <scratch worktree>   a git worktree of the commit under test with a configured, built tree in `build/` (Ninja, Release,
                       -DSUPERSONIC_WERROR=ON); the file src/core/SimulationDriver.cpp of it is edited and `git checkout`ed
  <unmodified checkout> a checkout of the same commit whose sources are not edited (the working directory of the behaviour-only run)
  --line N             only the statement on line N (to try the tool)
About 25 s a statement (45 statements, 20 minutes on four CPUs); never run it in the working tree, and never on a tree you want to keep.
"""
import subprocess
import sys
from pathlib import Path


def sh(cmd, cwd, timeout=900):
    return subprocess.run(cmd, shell=True, cwd=str(cwd), capture_output=True, text=True, timeout=timeout)


def summary(binary, cwd, name):
    result = sh(f"timeout 300 {binary} 2>&1 | grep -E '^{name}:'; true", cwd)
    return result.stdout.strip() or "no summary (crash or timeout)"


def main(argv):
    if len(argv) < 4:
        sys.exit(__doc__)
    worktree = Path(argv[1]).resolve()
    clean = Path(argv[2]).resolve()
    out_path = argv[3]
    only = int(argv[5]) if len(argv) >= 6 and argv[4] == "--line" else None
    src = worktree / "src/core/SimulationDriver.cpp"
    original = src.read_text()
    lines = original.split("\n")
    begin = next(i for i, l in enumerate(lines) if l.startswith("void SimulationDriver::Simulate("))
    end = next(i for i in range(begin + 1, len(lines)) if lines[i].startswith("}"))
    candidates = [i for i in range(begin + 1, end)
                  if lines[i].strip() and not lines[i].strip().startswith("//") and lines[i].strip().endswith(";")]
    if only is not None:
        candidates = [i for i in candidates if i + 1 == only]
    suites = {"test_simdriver": worktree / "build/tests/test_simdriver", "test_debugdraw": worktree / "build/tests/test_debugdraw"}
    try:
        with open(out_path, "w") as out:
            out.write(f"{len(candidates)} single-line statement(s) of Simulate\n")
            for i in candidates:
                src.write_text("\n".join(lines[:i] + ["        // (statement removed by the sweep)"] + lines[i + 1:]))
                built = sh("cmake --build build --parallel 4 --target test_simdriver test_debugdraw > /dev/null 2>&1; echo $?", worktree)
                statement = lines[i].strip()
                if built.stdout.strip() != "0":
                    out.write(f"L{i + 1}: BUILD-FAIL  {statement}\n")
                else:
                    mutated = " ".join(f"{n}[{summary(b, worktree, n)}]" for n, b in suites.items())
                    behaviour = " ".join(f"{n}[{summary(b, clean, n)}]" for n, b in suites.items())
                    out.write(f"L{i + 1}: mutated text in cwd: {mutated} | behaviour only: {behaviour}  {statement}\n")
                out.flush()
    finally:
        src.write_text(original)
        sh("git checkout -q -- src", worktree)


if __name__ == "__main__":
    main(sys.argv)

#!/usr/bin/env python3
"""A statement-deletion sweep of the functions HU17's C6 created, in the shape of c4-sweep.py (and c3-sweep.py before it).

Every single-line statement of each named function is removed in turn (replaced by a comment), `test_simdriver`, `test_launchoptions`,
`test_hotreload` and `test_replay` are rebuilt and run, and one line per statement is written. `test_simdriver` runs twice: once with the MUTATED
text in the working directory (its source-text cases read it, so every removal in a file they read fails one of them) and once from an
UNMODIFIED checkout (BEHAVIOUR ONLY: the same binary, so only a world or a driver-only case can fail). The other three suites read no source and run once.
A statement whose removal does not compile is recorded as BUILD-FAIL; a run with no summary line (a hang stopped by the timeout, or a crash) is
recorded as such. The scratch worktree is restored at the end.

A statement here is a line that ends in `;` or in `}` and is not a bare brace or a comment: C6's functions are short or are read in pieces, and several are one-line
scopes (`{ SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_p.registry); }`) or a one-line `if (...) return;`. Multi-line
conditions (an `if (a || b || c) {` over three lines) are not deleted by this tool: they are mutated by hand, and kept as patches beside it.

usage: c6-sweep.py <scratch worktree> <unmodified checkout> <out file> [--targets FILE:Signature,FILE:Signature,...] [--only FILE:LINE] [--reuse-build-fails <earlier out file>]
  <scratch worktree>   a git worktree of the commit under test with a configured, built tree in `build/` (Ninja, Release,
                       -DSUPERSONIC_WERROR=ON); the swept files of it are edited and `git checkout`ed
  <unmodified checkout> a checkout of the same commit whose sources are not edited (the working directory of the behaviour-only run)
  --targets            where to look: `FILE:Prefix`, the file relative to the worktree and the first characters of the line that opens the function
                       (the default is every function C6 created: SimulationHost's constructor, destructor and members, RunHeadless and its pure
                       neighbours, HotReloadEngine::LoadInPlace, checkOpened and announceLoaded, and the two pure functions of LaunchOptions). The
                       function ends at the next line that begins with `}` in column zero.
  --only FILE:LINE     only the statement on that line of that file (to try the tool)
  --reuse-rows <file>  an earlier output of this tool over the same source text and the same cases, stopped before its end: its finished rows are written again as they were
  --timeout <s>        the seconds a suite may run before it counts as having no summary (default 300, ctest's TIMEOUT; a normal run of test_simdriver is about one second)
  --reuse-build-fails  an earlier output of this tool over the same source text: its BUILD-FAIL rows (same line, same statement) are written again without a build
About 60 s a statement (four suites rebuilt); never run it in the working tree, and never on a tree you want to keep.
"""
import re
import subprocess
import sys
from pathlib import Path

DEFAULT_TARGETS = ",".join([
    "src/core/SimulationHost.cpp:SimulationHost::LiveHost::LiveHost(",
    "src/core/SimulationHost.cpp:SimulationHost::LiveHost::~LiveHost(",
    "src/core/SimulationHost.cpp:SimulationHost::SimulationHost(",
    "src/core/SimulationHost.cpp:SimulationHost::~SimulationHost(",
    "src/core/SimulationHost.cpp:void SimulationHost::PushLayer(",
    "src/core/SimulationHost.cpp:void SimulationHost::RunFrame(",
    "src/core/SimulationHost.cpp:int SimulationHost::RunFrames(",
    "src/core/SimulationHost.cpp:int SimulationHost::RunUntil(",
    "src/core/SimulationHost.cpp:uint64_t SimulationHost::Hash(",
    "src/core/SimulationHost.cpp:uint64_t SimulationHost::Tick(",
    "src/core/SimulationHost.cpp:bool SimulationHost::Finish(",
    "src/core/SimulationHost.cpp:bool SimulationHost::ReplayExhausted(",
    "src/core/HeadlessRun.cpp:HeadlessResult HeadlessVerdict(",
    "src/core/HeadlessRun.cpp:const char* HeadlessResultName(",
    "src/core/HeadlessRun.cpp:int HeadlessExitCode(",
    "src/core/HeadlessRun.cpp:std::string HeadlessCutShortNote(",
    "src/core/HeadlessRun.cpp:std::string FormatHeadlessLine(",
    "src/core/HeadlessRun.cpp:int RunHeadless(",
    "src/core/HotReloadEngine.cpp:bool HotReloadEngine::LoadInPlace(",
    "src/core/HotReloadEngine.cpp:void HotReloadEngine::announceLoaded(",
    "src/core/HotReloadEngine.cpp:bool HotReloadEngine::checkOpened(",
    "src/core/LaunchOptions.cpp:int LaunchOptions::UsageErrorExit(",
    "src/core/LaunchOptions.cpp:std::string LaunchOptions::AppRefusal(",
    "src/core/RecordingSession.cpp:bool RecordingSession::ReplayExhausted(",
])


# The suites that can see a statement of each file: the ones that link the object, so the others are neither rebuilt nor run for it. test_simdriver runs for every file, since it
# reads the source text of all of them and runs the host.
SUITES_FOR = {
    "src/core/SimulationHost.cpp": ["test_simdriver"],
    "src/core/HeadlessRun.cpp": ["test_simdriver", "test_launchoptions"],
    "src/core/HotReloadEngine.cpp": ["test_simdriver", "test_hotreload"],
    "src/core/LaunchOptions.cpp": ["test_simdriver", "test_launchoptions"],
    "src/core/RecordingSession.cpp": ["test_simdriver", "test_replay"],
}


def sh(cmd, cwd, timeout=900):
    return subprocess.run(cmd, shell=True, cwd=str(cwd), capture_output=True, text=True, timeout=timeout)


TIMEOUT = 300


def summary(binary, cwd, name):
    # The summary line only: a suite also prints `<name>: ... NOT CHECKED ...` lines of its own (test_simdriver says so for the legs a build tree cannot make), and a
    # grep for the name alone returned both, which the table could not parse (found when the first sweep of the C6 files read 21 rows as unparsed).
    result = sh(f"timeout {TIMEOUT} {binary} 2>&1 | grep -E '^{name}: [0-9]+ checks, [0-9]+ failures'; true", cwd)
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
    reuse = None
    reuse_rows = None
    rest = argv[4:]
    while rest:
        if rest[0] == "--targets":
            targets = rest[1]
            rest = rest[2:]
        elif rest[0] == "--only":
            only = rest[1]
            rest = rest[2:]
        elif rest[0] == "--reuse-build-fails":
            reuse = rest[1]
            rest = rest[2:]
        elif rest[0] == "--reuse-rows":
            reuse_rows = rest[1]
            rest = rest[2:]
        elif rest[0] == "--timeout":
            global TIMEOUT
            TIMEOUT = int(rest[1])
            rest = rest[2:]
        else:
            sys.exit(__doc__)
    suites = {"test_simdriver": worktree / "build/tests/test_simdriver", "test_launchoptions": worktree / "build/tests/test_launchoptions",
              "test_hotreload": worktree / "build/tests/test_hotreload", "test_replay": worktree / "build/tests/test_replay"}
    # test_replay and test_hotreload write scratch files and do not read sources: they run from the tests folder of the build, as ctest runs them.
    cwd_of = {"test_simdriver": worktree, "test_launchoptions": worktree / "build/tests", "test_hotreload": worktree / "build/tests", "test_replay": worktree / "build/tests"}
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
    # A statement whose removal did not compile in an earlier sweep of THE SAME SOURCE FILE TEXT (the caller says so by passing the file) is not built again: a compile
    # failure does not depend on which tests exist. The row is copied into the new output with the words "(kept from <file>)" so the table says it.
    known_build_fails = {}
    for reuse_file in (reuse.split(",") if reuse else []):
        for line in open(reuse_file):
            if line.startswith("src/") and ": BUILD-FAIL  " in line:
                key, _, statement = line.rstrip("\n").partition(": BUILD-FAIL  ")
                known_build_fails[(key, statement)] = True
    # Whole rows of an earlier, interrupted run of THE SAME SOURCE TEXT (a run is stopped when a mutant that never ends has used its timeouts): written again as they were.
    known_rows = {}
    if reuse_rows:
        for line in open(reuse_rows):
            m = re.match(r"(src/\S+?:\d+): (.*?)  (\S.*)$", line.rstrip("\n")) if line.startswith("src/") else None
            if m and "BUILD-FAIL" not in m.group(2):
                known_rows[(m.group(1), m.group(3))] = line
    try:
        with open(out_path, "w") as out:
            out.write(f"{len(plan)} single-line statement(s) in {len(set(p[3] for p in plan))} function(s)\n")
            for file_name, i, statement, prefix in plan:
                lines = originals[file_name].split("\n")
                indent = lines[i][: len(lines[i]) - len(lines[i].lstrip())]
                (worktree / file_name).write_text("\n".join(lines[:i] + [indent + "// (statement removed by the sweep)"] + lines[i + 1:]))
                names = SUITES_FOR.get(file_name, list(suites))
                if (f"{file_name}:{i + 1}", statement) in known_rows:
                    out.write(known_rows[(f"{file_name}:{i + 1}", statement)])
                    out.flush()
                    (worktree / file_name).write_text(originals[file_name])
                    continue
                if (f"{file_name}:{i + 1}", statement) in known_build_fails:
                    out.write(f"{file_name}:{i + 1}: BUILD-FAIL  {statement}\n")
                    out.flush()
                    (worktree / file_name).write_text(originals[file_name])
                    continue
                built = sh("cmake --build build --parallel 4 --target " + " ".join(names) + " > /dev/null 2>&1; echo $?", worktree)
                if built.stdout.strip() != "0":
                    out.write(f"{file_name}:{i + 1}: BUILD-FAIL  {statement}\n")
                else:
                    mutated = " ".join(f"{n}[{summary(b, cwd_of[n], n)}]" for n, b in suites.items() if n in names)
                    behaviour = f"test_simdriver[{summary(suites['test_simdriver'], clean, 'test_simdriver')}]"
                    out.write(f"{file_name}:{i + 1}: mutated text in cwd: {mutated} | behaviour only: {behaviour}  {statement}\n")
                out.flush()
                (worktree / file_name).write_text(originals[file_name])
    finally:
        for file_name, text in originals.items():
            (worktree / file_name).write_text(text)
        sh("git checkout -q -- src", worktree)


if __name__ == "__main__":
    main(sys.argv)

#!/usr/bin/env python3
"""Mutation runner for card S22b.

usage: mutate_fast.py <scratch worktree> <mutants.py> <out dir> [ids...]

Works ONLY from a scratch worktree (the folder's name must hold "mut" and it must be under /tmp: `git worktree add --detach /tmp/w1-mut-s22b <tip>`).
For each mutant: the source file's text with ONE deliberate defect is written to a folder of its own, the diff against the checkout is saved as
a patch (`git apply` reads it from the worktree's root), the ONE translation unit is compiled at -O0, and each named suite is linked against the
unmutated libSupersonicCore.a of a Release build of the same tree (the mutated object first, so the archive's own copy of that unit is not
pulled in) and run from the worktree's root. A suite that fails, crashes or times out CATCHES the mutant; one that passes does not; a mutant that
does not compile or link is NOFIT and is not a mutant. Before any of that, the UNMUTATED unit is linked against every suite: a control that
fails ends the run, since no verdict would mean anything.

Environment: MUT_LIB (the archive), MUT_GLFW (libglfw3.a of the same build tree).
"""
import difflib
import os
import re
import shutil
import subprocess
import sys
import time

WORK, SPEC, OUT = [os.path.abspath(p) for p in sys.argv[1:4]]
ONLY = set(sys.argv[4:])
if not WORK.startswith("/tmp/") or "mut" not in os.path.basename(WORK):
    sys.exit("refusing to run in %s: not a scratch worktree (/tmp/...mut...)" % WORK)
LIB = os.environ.get("MUT_LIB", "/home/user/w1c/build-w/libSupersonicCore.a")
GLFW = os.environ.get("MUT_GLFW", "/home/user/w1c/build-w/third_party/glfw-3.4/src/libglfw3.a")
SCRATCH = os.environ.get("MUT_SCRATCH", "/tmp/w1-mut-run")
DEFS = "-DGLFW_INCLUDE_NONE -DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DGLM_FORCE_RADIANS -DSUPERSONIC_PLATFORM_LINUX=1".split()
INC = ["-I%s/%s" % (WORK, d) for d in (
    "tests", "src", "third_party/glm", "third_party/stb", "third_party/tinygltf", "third_party/imgui",
    "third_party/imgui/backends", "third_party/imguizmo", "third_party/dr_libs", "third_party/entt-3.13.2/src",
    "third_party/VulkanMemoryAllocator-3.1.0/include", "third_party/glfw-3.4/include")]
FLAGS = ["-O0", "-std=c++20", "-ffp-contract=off", "-w"]
LIBS = [LIB, "/usr/lib/x86_64-linux-gnu/libvulkan.so", GLFW, "/usr/lib/x86_64-linux-gnu/librt.a", "-lm", "-ldl", "/usr/lib/x86_64-linux-gnu/libasound.so"]

ns = {}
exec(open(SPEC).read(), ns)
MUTANTS = ns["MUTANTS"]
os.makedirs(OUT, exist_ok=True)
os.makedirs(SCRATCH, exist_ok=True)


def run(cmd, timeout=900, cwd=None, env=None):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=cwd, env=env)
        return p.returncode, p.stdout + p.stderr
    except subprocess.TimeoutExpired:
        return -99, "timeout"


def compile_to(src, obj):
    return run(["g++"] + FLAGS + DEFS + INC + ["-I" + os.path.dirname(src), "-c", src, "-o", obj])


# The suites' objects, compiled once.
test_objs = {}
needed = sorted({t for m in MUTANTS if not ONLY or m["id"] in ONLY for t in m["tests"]})
for t in needed:
    obj = "%s/%s.o" % (SCRATCH, t)
    if not os.path.exists(obj):
        rc, log = compile_to("%s/tests/%s.cpp" % (WORK, t), obj)
        if rc != 0:
            sys.exit("cannot compile %s:\n%s" % (t, log[:3000]))
    test_objs[t] = obj


def evaluate(unit, folder, tests):
    """Link and run each suite against the object `unit`; returns (verdict, detail)."""
    caught = []
    for t in tests:
        exe = "%s/%s" % (folder, t)
        rc, log = run(["g++", "-o", exe, test_objs[t], unit] + LIBS)
        if rc != 0:
            return "NOFIT", "link: " + (log.strip().splitlines()[-1][:160] if log.strip() else "")
        rc, log = run([exe], timeout=300, cwd=WORK)
        os.remove(exe)
        if rc not in (0, 77):
            summary = [l for l in log.splitlines() if " checks, " in l]
            caught.append("%s (exit %d%s)" % (t, rc, ", " + summary[-1].split(":")[-1].strip() if summary else ""))
    return ("CAUGHT" if caught else "MISSED"), "; ".join(caught)


# The control, one per distinct source file.
controls = {}
for m in MUTANTS:
    if ONLY and m["id"] not in ONLY:
        continue
    key = (m["file"], tuple(m["tests"]))
    if key in controls:
        continue
    folder = "%s/control-%d" % (SCRATCH, len(controls))
    os.makedirs(folder, exist_ok=True)
    src = "%s/%s" % (WORK, m["file"])
    rc, log = compile_to(src, folder + "/m.o")
    if rc != 0:
        sys.exit("control does not compile (%s):\n%s" % (m["file"], log[:3000]))
    verdict, detail = evaluate(folder + "/m.o", folder, m["tests"])
    if verdict != "MISSED":
        sys.exit("CONTROL FAILED for %s against %s (%s %s): the unmutated unit does not pass, so no verdict would mean anything" %
                 (m["file"], ",".join(m["tests"]), verdict, detail))
    controls[key] = True
print("controls: the unmutated units pass their suites (%d)" % len(controls), flush=True)

results = open(os.path.join(OUT, "results.tsv"), "a")
for m in MUTANTS:
    if ONLY and m["id"] not in ONLY:
        continue
    started = time.time()
    path = "%s/%s" % (WORK, m["file"])
    original = open(path, newline="").read()
    if original.count(m["old"]) != 1:
        results.write("%s\t%s\tANCHOR\tthe text occurs %d times\t\n" % (m["id"], m["name"], original.count(m["old"])))
        results.flush()
        print("%s: anchor matched %d times" % (m["id"], original.count(m["old"])), flush=True)
        continue
    mutated = original.replace(m["old"], m["new"], 1)
    folder = "%s/%s" % (SCRATCH, m["id"])
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    src = "%s/%s" % (folder, os.path.basename(m["file"]))
    open(src, "w", newline="").write(mutated)
    patch = "".join(difflib.unified_diff(original.splitlines(True), mutated.splitlines(True), "a/" + m["file"], "b/" + m["file"], n=3))
    open(os.path.join(OUT, "%s-%s.patch" % (m["id"], m["name"])), "w").write("diff --git a/%s b/%s\n%s" % (m["file"], m["file"], patch))
    rc, log = compile_to(src, folder + "/m.o")
    if rc != 0:
        tail = " | ".join(log.strip().splitlines()[-2:])[:200]
        results.write("%s\t%s\tNOFIT\tcompile: %s\t\n" % (m["id"], m["name"], tail))
        results.flush()
        print("%s: did not compile" % m["id"], flush=True)
        shutil.rmtree(folder, ignore_errors=True)
        continue
    verdict, detail = evaluate(folder + "/m.o", folder, m["tests"])
    results.write("%s\t%s\t%s\t%s\t%.0fs\n" % (m["id"], m["name"], verdict, detail, time.time() - started))
    results.flush()
    print("%s %s: %s %s" % (m["id"], m["name"], verdict, detail), flush=True)
    shutil.rmtree(folder, ignore_errors=True)
results.close()

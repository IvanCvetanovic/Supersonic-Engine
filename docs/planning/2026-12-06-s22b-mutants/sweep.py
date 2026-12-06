#!/usr/bin/env python3
"""Statement-deletion sweep for card S22b (the runner of S5's, with its paths).

usage: sweep.py <label> <source file, relative to the checkout> <ranges "a-b,c-d"> <tests "t1,t2,..."> [jobs] [--list]

For every statement of <source> that lies inside the given 1-based line ranges, in turn: replace it with ';', compile the ONE
translation unit, link each named suite against the unmutated libSupersonicCore.a of the final tree with the mutated object
FIRST (so the archive's own copy of that unit is not pulled in), run it, and record KILLED (a suite failed, crashed or timed
out), SURVIVED (every suite passed) or NOFIT (the mutant did not compile or did not link, so it is not a mutant).  A `return`
is not deleted (flowing off the end of a function is undefined, and the result would be a crash that says nothing).

Nothing under the checkout is written: the sources are a `git archive` snapshot of HEAD under /tmp/w1-sweep/tree and every
run happens in a folder of its own with its own TMPDIR, because several suites write fixed names into the working directory and
into the temporary directory.
"""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

CHECKOUT = "/home/user/w1c"
SWEEP = os.environ.get("SWEEP_DIR", "/tmp/w1-sweep-s22b")
TREE = SWEEP + "/tree"
# The unmutated archive of the tree the snapshot is of: build-w, the Release tree of the checkout, built at the commit the snapshot is of.
LIB = os.environ.get("SWEEP_LIB", CHECKOUT + "/build-w/libSupersonicCore.a")
GLFW = os.environ.get("SWEEP_GLFW", CHECKOUT + "/build-w/third_party/glfw-3.4/src/libglfw3.a")
OUT = os.environ.get("SWEEP_OUT", "/home/user/w1-evidence/S22b/sweep")
DEFS = "-DGLFW_INCLUDE_NONE -DGLM_ENABLE_EXPERIMENTAL -DGLM_FORCE_DEPTH_ZERO_TO_ONE -DGLM_FORCE_RADIANS -DSUPERSONIC_AUDIO_ALSA=1 -DSUPERSONIC_PLATFORM_LINUX=1".split()
INC = ["-I%s/%s" % (TREE, d) for d in (
    "tests", "src", "third_party/glm", "third_party/stb", "third_party/tinygltf", "third_party/imgui",
    "third_party/imgui/backends", "third_party/imguizmo", "third_party/dr_libs", "third_party/entt-3.13.2/src",
    "third_party/VulkanMemoryAllocator-3.1.0/include", "third_party/glfw-3.4/include")]
FLAGS = ["-O0", "-std=c++20", "-ffp-contract=off", "-w"]
LIBS = [LIB, "/usr/lib/x86_64-linux-gnu/libvulkan.so", GLFW, "/usr/lib/x86_64-linux-gnu/librt.a", "-lm", "-ldl",
        "/usr/lib/x86_64-linux-gnu/libasound.so"]


def run(cmd, timeout=600, env=None, cwd=None):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=env, cwd=cwd)
        return p.returncode, p.stdout + p.stderr
    except subprocess.TimeoutExpired:
        return -99, "timeout"


def snapshot():
    if os.path.isdir(TREE + "/src"):
        return
    os.makedirs(TREE, exist_ok=True)
    tar = subprocess.Popen(["git", "-C", CHECKOUT, "archive", "HEAD"], stdout=subprocess.PIPE)
    subprocess.check_call(["tar", "-x", "-C", TREE], stdin=tar.stdout)
    tar.wait()


def parse_ranges(text):
    return [tuple(int(x) for x in part.split("-")) for part in text.split(",")]


def statements(lines, ranges):
    """(first, last) 0-based line pairs of single statements inside the ranges."""
    found = []
    inside = lambda i: any(a - 1 <= i <= b - 1 for a, b in ranges)
    i, n = 0, len(lines)
    while i < n:
        if not inside(i):
            i += 1
            continue
        text = lines[i].strip()
        if not text or text.startswith(("//", "#", "/*", "*")):
            i += 1
            continue
        j, acc = i, ""
        while j < n:
            t = re.sub(r"//.*$", "", lines[j])
            t = re.sub(r'"(\\.|[^"\\])*"', '""', t)
            t = re.sub(r"'(\\.|[^'\\])'", "' '", t)
            acc += t
            depth = acc.count("(") - acc.count(")") + acc.count("[") - acc.count("]")
            s = t.rstrip()
            if depth <= 0 and (s.endswith((";", "{", "}", ":"))):
                break
            j += 1
        full = acc.strip()
        balanced = full.count("{") == full.count("}")
        is_statement = (full.endswith(";") and balanced and not full.startswith(("for (", "for(", "case ", "default:", "return", "} "))
                        and not re.match(r"^(struct|class|enum|using|typedef|static_assert|constexpr|template)\b", full))
        if is_statement and inside(j):
            found.append((i, j))
        i = j + 1
    return found


def compile_to(src, obj, extra=()):
    return run(["g++"] + FLAGS + DEFS + INC + list(extra) + ["-c", src, "-o", obj])


def main():
    argv = sys.argv[1:]
    if "--survivors" in argv:
        del argv[argv.index("--survivors") + 1]
    args = [a for a in argv if not a.startswith("--")]
    label, source, ranges_text, tests_text = args[:4]
    jobs = int(args[4]) if len(args) > 4 else 2
    snapshot()
    src_path = os.path.join(TREE, source)
    lines = open(src_path).read().split("\n")
    stmts = statements(lines, parse_ranges(ranges_text))
    # --survivors <tsv>: only the statements an earlier sweep of the same file left SURVIVED (a second look after cases were added)
    if "--survivors" in sys.argv:
        earlier = sys.argv[sys.argv.index("--survivors") + 1]
        keep = set()
        for row in open(earlier):
            cols = row.rstrip("\n").split("\t")
            if len(cols) > 2 and cols[1] == "SURVIVED":
                keep.add(cols[0])
        stmts = [(a, b) for a, b in stmts if "%d-%d" % (a + 1, b + 1) in keep]
    if "--list" in sys.argv:
        for a, b in stmts:
            print("%d-%d\t%s" % (a + 1, b + 1, " ".join(l.strip() for l in lines[a:b + 1])[:110]))
        print(len(stmts), "statements")
        return
    tests = tests_text.split(",")
    # test_scriptabi holds ONE wall-clock check (S4: the cost of getWorldPosition grows with the depth, not its square; its own comment
    # says wall-clock times are noise on a loaded machine). A failure of that check alone says nothing about a mutant, so it is not a kill.
    timing_lines = {}
    for t in tests:
        text = open("%s/tests/%s.cpp" % (TREE, t)).read().split("\n")
        timing_lines[t] = {i + 1 for i, line in enumerate(text) if "CHECK_MSG(growth < 9.0" in line}
    work = "%s/work/%s" % (SWEEP, label)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    os.makedirs(OUT, exist_ok=True)
    test_objs = {}
    for t in tests:
        obj = "%s/obj-%s.o" % (SWEEP, t)
        if not os.path.exists(obj):
            rc, log = compile_to("%s/tests/%s.cpp" % (TREE, t), obj)
            if rc != 0:
                sys.exit("cannot compile %s:\n%s" % (t, log[:2000]))
        test_objs[t] = obj

    def folder_for(d):
        """A run folder with its own cwd and TMPDIR; the checkout's entries are symlinked in (read only use)."""
        cwd = d + "/cwd"
        os.makedirs(cwd, exist_ok=True)
        os.makedirs(d + "/tmp", exist_ok=True)
        for entry in os.listdir(TREE):
            link = os.path.join(cwd, entry)
            if not os.path.lexists(link):
                os.symlink(os.path.join(TREE, entry), link)
        env = dict(os.environ, TMPDIR=d + "/tmp")
        return cwd, env

    def evaluate(unit, d):
        """Link and run every suite against the object `unit`. Returns (verdict, detail)."""
        cwd, env = folder_for(d)
        flaky = []
        for t in tests:
            exe = "%s/%s" % (d, t)
            rc, log = run(["g++", "-o", exe, test_objs[t], unit] + LIBS)
            if rc != 0:
                return "NOFIT-link", log.strip().splitlines()[-1][:160] if log.strip() else ""
            rc, log = run([exe], timeout=240, env=env, cwd=cwd)
            if rc == 1 and timing_lines[t]:
                fails = [int(m.group(1)) for m in re.finditer(r"FAIL \S+%s\.cpp:(\d+)" % t, log)]
                if fails and all(n in timing_lines[t] for n in fails):
                    flaky.append("%s: only its wall-clock check failed" % t)
                    rc = 0
            if rc not in (0, 77):
                # A kill must repeat: test_scriptabi holds one wall-clock check (S4) that fails on a loaded box, and a shared machine
                # is what this runs on. A failure that does not come back is not a verdict about the mutant.
                rc2, log2 = run([exe], timeout=240, env=env, cwd=cwd)
                if rc2 in (0, 77):
                    flaky.append("%s failed once (exit %d) and passed on the repeat" % (t, rc))
                    os.remove(exe)
                    continue
                os.remove(exe)
                return "KILLED", "%s (exit %d, again %d)" % (t, rc, rc2)
            os.remove(exe)
        return "SURVIVED", "; ".join(flaky)

    # the control: the unmutated unit must pass every suite, or the sweep says nothing
    ctl = work + "/control"
    os.makedirs(ctl)
    rc, log = compile_to(src_path, ctl + "/m.o", ["-I" + os.path.dirname(src_path)])
    if rc != 0:
        sys.exit("control does not compile:\n" + log[:2000])
    verdict, detail = evaluate(ctl + "/m.o", ctl)
    if verdict != "SURVIVED":
        sys.exit("CONTROL FAILED (%s %s): the unmutated unit does not pass the suites, so no verdict would mean anything" % (verdict, detail))
    print("control: the unmutated unit passes %s" % ", ".join(tests), flush=True)

    def one(item):
        idx, (a, b) = item
        d = "%s/m%d" % (work, idx)
        os.makedirs(d, exist_ok=True)
        original = " ".join(l.strip() for l in lines[a:b + 1])
        mutated = lines[:a] + ["/* deleted: " + original.replace("*/", "* /") + " */ ;"] + lines[b + 1:]
        msrc = "%s/%s" % (d, os.path.basename(source))
        open(msrc, "w").write("\n".join(mutated))
        rc, log = compile_to(msrc, d + "/m.o", ["-I" + os.path.dirname(src_path)])
        if rc != 0:
            res = (a + 1, b + 1, "NOFIT-compile", "", original)
        else:
            verdict, detail = evaluate(d + "/m.o", d)
            res = (a + 1, b + 1, verdict, detail, original)
        shutil.rmtree(d, ignore_errors=True)
        return res

    started = time.time()
    results = []
    with open("%s/%s.tsv" % (OUT, label), "w") as out, concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for res in pool.map(one, enumerate(stmts)):
            results.append(res)
            out.write("%d-%d\t%s\t%s\t%s\n" % (res[0], res[1], res[2], res[3], res[4][:150]))
            out.flush()
    count = lambda v: sum(1 for r in results if r[2] == v)
    print("%s: %d statements, %d KILLED, %d SURVIVED, %d NOFIT (%.0f s)" % (
        label, len(results), count("KILLED"), count("SURVIVED"), count("NOFIT-compile") + count("NOFIT-link"), time.time() - started))


main()

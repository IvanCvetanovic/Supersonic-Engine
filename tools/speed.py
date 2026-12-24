#!/usr/bin/env python3
"""The speed alarm: what the engine does on four fixed scenes, counted exactly, and what it costs on this machine, recorded.

A smoke alarm, not a goal. Counts are asserted; milliseconds are recorded and, when they move, WARNED about - never failed:
a threshold on a time is flaky across machines and gets deleted within a month (docs/planning/2026-11-27-plan/cards/S28.md).

    tools/speed.py run      [--exe E] [--bench B] [--only a,b] [--engine-arg=A]...
    tools/speed.py check    [--exe E] [--bench B] [--only a,b] [--machine M]
    tools/speed.py record   [--exe E] [--bench B] [--only a,b] [--machine M] [--counts] [--engine-arg=--gpu-timers]
    tools/speed.py selftest [--exe E] [--bench B] [--no-engine]

THE SCENES are tests/SpeedScenes.hpp's four (cubes_10k, bodies_1k, characters_300, lit2d). `speed_bench --write-scenes` writes
them as .scene files, and each is run as a packaged game (a copy of the engine with a game.manifest beside it, as tools/
fixtures.py does, so the run is the scene at exactly the window's size and not the editor's viewport):

    SupersonicEngine --hidden --fixed-step --frames 300 --window 1280x720 --scene <scene>

Passing --scene enters Play, so physics and animation run. lit2d is written WITHOUT its 64 shadow strips (a .scene cannot carry
them: Light2DShadowsComponent is runtime only), so this tool never times the strip path of the shader; test_gpupass covers it.

WHAT `check` ASSERTS. The run's [Counts] and [Sim] blocks (src/core/RunReport.hpp) are CPU planner and simulation output, the
same on lavapipe and on any laptop, so they are compared EXACTLY with the "engine" section of tools/speed/counts.json: every
[Counts] row's median, every [Sim] row's median and worst, and "Dropped draws" must be absent (zero). A row the block leaves out
(it was zero all run) is read as zero ONLY once the block's sentinel row ("Drawables drawn" for [Counts], "Transform passes" for
[Sim]) has been seen: a scene that draws nothing is a failure, not a pass. Milliseconds are printed against this machine's own
baseline (tools/speed/baselines/<machine>.json, machine from --machine or SUPERSONIC_MACHINE) as a WARNING when a zone's median is
over 1.25 times the baseline's and over 0.3 ms more; with no baseline for the machine the tool says so and carries on.

WHAT `record` WRITES. tools/speed/baselines/<machine>.json, format 1: the machine, its GPU (the engine's own log lines), CPU, OS,
compiler and build, the engine commit, and per scene the frames, window, [Counts] and [Sim] rows, the CPU zones' median and worst
(and the [Gpu] block's, when the run asked for it with --engine-arg=--gpu-timers) and the allocations speed_bench counted.
There is no p95 and no whole-frame total: the run prints a median and a worst per zone only (p95 exists in FramePerf's summary,
which a game gets through its own --perf-log flag). With --counts it also writes the "engine" section of counts.json, once: it
refuses to replace one that is there without --replace-counts, because a counts file edited to make a failing run pass defeats it.

Exit codes: 0 pass, 1 failure, 2 usage, 77 not checked. Stdlib only, Python 3.8 or newer.
"""

import argparse
import contextlib
import io
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fixtures  # noqa: E402  (shares the packaged-game launcher and the device parsing; stdlib only)

ROOT = fixtures.ROOT
COUNTS_FILE = os.path.join(ROOT, "tools", "speed", "counts.json")
BASELINE_DIR = os.path.join(ROOT, "tools", "speed", "baselines")

ToolError = fixtures.ToolError

WINDOW = "1280x720"
# The scenes and how many frames each is run for. The counts are exact for this number of frames and no other (a median over
# 300 frames of a scene that is still settling is not the median over 100), so the number is in the counts file and a different
# one is refused.
SCENES = [("cubes_10k", 300), ("bodies_1k", 300), ("characters_300", 300), ("lit2d", 300)]

COUNTS_SENTINEL = "Drawables drawn"
SIM_SENTINEL = "Transform passes"
# The rows each block can print, in the order it prints them (src/core/RunReport.cpp). A row a block leaves out was zero all run.
COUNTS_ROWS = ["Drawables drawn", "Drawables culled", "Blended drawables", "Draw calls", "Pipeline binds", "Mesh binds",
               "Material binds", "Particles", "Shadow casters", "Shadow culled", "Skinned matrices", "Shadow passes saved",
               "Dropped draws", "UI image uploads", "UI upload bytes", "UI uploads waiting",
               "Depth prepass draws", "Skinned dropped", "LOD 0 drawn", "LOD 1 drawn", "LOD 2 drawn", "LOD 3+ drawn",
               "Triangles drawn", "Surface shader fallbacks", "Particle runs", "UI element visits"]
SIM_ROWS = ["Colliders", "Static bodies", "Kinematic bodies", "Awake bodies", "Sleeping bodies", "Joints", "Particle emitters",
            "Particles live", "Physics steps", "Broadphase pairs", "Contact points", "Trigger overlaps", "Transform passes",
            "Transforms resolved", "Animators advanced", "Poses evaluated", "Scripts run"]
GPU_ROWS = ["Shadow", "Scene", "Post", "Overlay", "UI", "Total"]

MS_RATIO = 1.25          # a zone's median over this times the baseline's ...
MS_ABSOLUTE = 0.3        # ... and over this many milliseconds more, warns
RUN_TIMEOUT_SECONDS = 1800
EXIT_NOT_CHECKED = 77
FORMAT = 1


# --------------------------------------------------------------------------------------------
# Parsing the report a --frames run prints
# --------------------------------------------------------------------------------------------

HEADER = re.compile(r"^\[(Profiler|Counts|Sim|Gpu)\]")
ROW = re.compile(r"^  (?P<name>[^:]+): (?P<median>-?[0-9.]+(?:e[-+]?[0-9]+)?)(?: ms)? \(worst (?P<worst>-?[0-9.]+(?:e[-+]?[0-9]+)?)"
                 r"(?: on frame (?P<frame>[0-9]+))?\)\s*$")
FRAMES = re.compile(r"over (\d+) frame")


class Report:
    """One run's report: the four blocks as dictionaries of rows, and how many frames each was taken over."""

    def __init__(self):
        self.profiler = {}   # zone -> {"median": float, "worst": float, "worstFrame": int}
        self.counts = {}     # row -> {"median": int, "worst": int}
        self.sim = {}
        self.gpu = {}
        self.frames = {}     # block -> frame count
        self.blocks = set()
        self.gpu_note = None  # the "[Gpu] No GPU timestamp was read: ..." line, when that is what the block says
        self.build = None


def _number(text, integer):
    value = float(text)
    return int(value) if integer else value


def parse_report(text):
    """The [Profiler], [Counts], [Sim] and [Gpu] blocks of an engine run's stdout.

    A block starts at a line that begins with its name in square brackets and ends at the first line that is not indented, which
    is how tools/verify-frames.sh ends [Counts], so a block added after one never changes what the other holds.
    """
    report = Report()
    current = None
    for line in text.splitlines():
        header = HEADER.match(line)
        if header:
            current = header.group(1)
            report.blocks.add(current)
            frames = FRAMES.search(line)
            if frames:
                report.frames[current] = int(frames.group(1))
            if current == "Profiler":
                build = re.search(r"\(([^)]*)\):\s*$", line)
                report.build = build.group(1) if build else None
            if current == "Gpu" and "No GPU timestamp was read" in line:
                report.gpu_note = line
            continue
        if current is None:
            continue
        if not line.startswith("  "):
            current = None
            continue
        row = ROW.match(line)
        if not row:
            continue
        name = row.group("name")
        if current == "Profiler":
            report.profiler[name] = {"median": float(row.group("median")), "worst": float(row.group("worst")),
                                     "worstFrame": int(row.group("frame") or 0)}
        elif current == "Gpu":
            report.gpu[name] = {"median": float(row.group("median")), "worst": float(row.group("worst")),
                                "worstFrame": int(row.group("frame") or 0)}
        else:
            target = report.counts if current == "Counts" else report.sim
            target[name] = {"median": _number(row.group("median"), True), "worst": _number(row.group("worst"), True)}
    return report


def rows_of(report, block):
    """Every row of [Counts] or [Sim], absent rows read as zero - and only if the block's sentinel row was seen.

    A row the block leaves out was zero all run, which means something only if the block is a block about a scene that did
    anything: a scene that draws nothing prints no "Drawables drawn" either, and reading its missing rows as zeros would make
    an empty run look like a perfectly quiet one.
    """
    if block == "Counts":
        names, sentinel, found = COUNTS_ROWS, COUNTS_SENTINEL, report.counts
        about = "a scene that draws nothing is a failure, not a pass"
    else:
        names, sentinel, found = SIM_ROWS, SIM_SENTINEL, report.sim
        about = "a run that never resolved a transform is not a run of this engine"
    if block not in report.blocks:
        raise ToolError("the run printed no [%s] block (is this an engine from before the S28 change?)" % block)
    if sentinel not in found:
        raise ToolError("the [%s] block has no \"%s\" row: %s. Rows it holds: %s"
                        % (block, sentinel, about, ", ".join(found) or "none"))
    unknown = [name for name in found if name not in names]
    if unknown:
        raise ToolError("the [%s] block has rows this tool does not know (%s): RunReport.cpp and tools/speed.py disagree"
                        % (block, ", ".join(unknown)))
    return {name: found.get(name, {"median": 0, "worst": 0}) for name in names}


# --------------------------------------------------------------------------------------------
# Comparing
# --------------------------------------------------------------------------------------------

def counts_entry(report, frames):
    """What the counts file records for a scene: every row's median (and worst), zero rows included."""
    return {"frames": frames,
            "counts": {name: dict(row) for name, row in rows_of(report, "Counts").items()},
            "sim": {name: dict(row) for name, row in rows_of(report, "Sim").items()}}


def compare_counts(scene, expected, report, frames):
    """The failures: every difference between a run and the counts file's entry for the scene, each naming the row."""
    failures = []
    if not isinstance(expected, dict):
        return ["%s: the counts file has no entry for this scene (record it: tools/speed.py record --counts)" % scene]
    if expected.get("frames") != frames:
        failures.append("%s: ran %d frames, the file's counts are for %s (the counts are exact for one number of frames only)"
                        % (scene, frames, expected.get("frames")))
        return failures
    actual = counts_entry(report, frames)
    for block, label, with_worst in (("counts", "[Counts]", False), ("sim", "[Sim]", True)):
        recorded = expected.get(block)
        if not isinstance(recorded, dict):
            failures.append("%s: the counts file has no %s section for this scene" % (scene, label))
            continue
        for name in (COUNTS_ROWS if block == "counts" else SIM_ROWS):
            want = recorded.get(name)
            if want is None:
                failures.append("%s: %s \"%s\": the counts file has no value for it" % (scene, label, name))
                continue
            got = actual[block][name]
            if got["median"] != want.get("median"):
                failures.append("%s: %s \"%s\" median is %s, the file says %s"
                                % (scene, label, name, got["median"], want.get("median")))
            if with_worst and got["worst"] != want.get("worst"):
                failures.append("%s: %s \"%s\" worst is %s, the file says %s"
                                % (scene, label, name, got["worst"], want.get("worst")))
    dropped = actual["counts"]["Dropped draws"]
    if dropped["worst"] != 0:
        failures.append("%s: the renderer REFUSED draws (Dropped draws worst %d): an instance buffer was full and part of the "
                        "scene was not drawn" % (scene, dropped["worst"]))
    return failures


def compare_ms(scene, baseline_entry, report):
    """Warnings, never failures: a zone slower than this machine's own baseline by both a ratio and an absolute amount."""
    warnings = []
    zones = ((baseline_entry or {}).get("cpuMs") or {}).get("zones") or {}
    for zone, now in report.profiler.items():
        before = zones.get(zone)
        if not before:
            continue
        b, a = before.get("median", 0.0), now["median"]
        if a > MS_RATIO * b and a - b > MS_ABSOLUTE:
            warnings.append("%s: \"%s\" median %.3f ms against this machine's baseline %.3f ms (%.2fx)"
                            % (scene, zone, a, b, a / b if b > 0 else float("inf")))
    return warnings


# --------------------------------------------------------------------------------------------
# Running the engine
# --------------------------------------------------------------------------------------------

def find_bench(explicit, exe):
    """speed_bench: beside the engine's tree (tools/bench/), or where --bench says."""
    if explicit:
        if not os.path.isfile(explicit):
            raise ToolError("no speed_bench at %s" % explicit)
        return os.path.abspath(explicit)
    base = os.path.dirname(os.path.abspath(exe))
    for candidate in ("tools/bench/speed_bench", "tools/bench/Release/speed_bench", "tools/bench/RelWithDebInfo/speed_bench",
                      "tools/bench/Debug/speed_bench", "tools/bench/speed_bench.exe", "tools/bench/Release/speed_bench.exe",
                      "tools/bench/RelWithDebInfo/speed_bench.exe", "tools/bench/Debug/speed_bench.exe"):
        path = os.path.join(base, candidate)
        if os.path.isfile(path):
            return path
    # The engine of a multi-config tree sits one level down (build/Release/SupersonicEngine.exe); the bench beside the tree.
    parent = os.path.dirname(base)
    for candidate in ("tools/bench/Release/speed_bench.exe", "tools/bench/speed_bench.exe", "tools/bench/Release/speed_bench"):
        path = os.path.join(parent, candidate)
        if os.path.isfile(path):
            return path
    raise ToolError("no speed_bench next to the engine: build it (-DSUPERSONIC_BUILD_BENCHMARKS=ON, target speed_bench), or pass --bench")


class RealRunner:
    """Runs the real engine: the scenes written by speed_bench, each as a packaged game."""

    def __init__(self, exe, bench, workdir, extra_args=()):
        self.exe = exe
        self.bench = bench
        self.workdir = workdir
        self.extra_args = list(extra_args)
        self.engine = fixtures.Engine(exe, workdir, "speed")
        self.scene_dir = os.path.join(workdir, "scenes")

    def write_scenes(self):
        os.makedirs(self.scene_dir, exist_ok=True)
        done = subprocess.run([self.bench, "--write-scenes", self.scene_dir], cwd=ROOT, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=RUN_TIMEOUT_SECONDS)
        if done.returncode != 0:
            raise ToolError("speed_bench --write-scenes failed (exit %d):\n%s"
                            % (done.returncode, done.stdout.decode("utf-8", errors="replace")[-2000:]))

    def run_scene(self, name, frames):
        scene = os.path.join(self.scene_dir, name + ".scene")
        if not os.path.isfile(scene):
            raise ToolError("speed_bench wrote no %s" % scene)
        command = [self.engine.path, "--hidden", "--frames", str(frames), "--fixed-step", "--window", WINDOW,
                   "--scene", scene] + self.extra_args
        start = time.time()
        try:
            done = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=RUN_TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            raise ToolError("%s: the engine did not finish in %d s" % (name, RUN_TIMEOUT_SECONDS))
        log = done.stdout.decode("utf-8", errors="replace")
        if done.returncode != 0:
            raise ToolError("%s: the engine failed (exit %d).\n%s" % (name, done.returncode, "\n".join(log.splitlines()[-25:])))
        if fixtures.GAME_LINE not in log:
            raise ToolError("%s: the engine did not start as a game (no \"%s\" in its log): the game.manifest beside the copy was "
                            "not read, so this run would be the editor's, whose viewport follows its layout and imgui.ini"
                            % (name, fixtures.GAME_LINE))
        return log, time.time() - start

    def allocations(self):
        """speed_bench's own count of what each system allocates in a steady frame, or None where it does not count."""
        done = subprocess.run([self.bench, "--print-allocations"], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              timeout=RUN_TIMEOUT_SECONDS)
        if done.returncode != 0:
            return None
        text = done.stdout.decode("utf-8", errors="replace")
        start = text.find('"')
        if start < 0:
            return None
        try:
            return json.loads("{" + text[start:] + "}")
        except ValueError:
            return None

    def device(self, log):
        return fixtures.parse_device(log)


def run_scenes(runner, only, frames_override=None):
    """Every scene run once: {name: {"frames", "log", "seconds", "report"}}. Failures of the run itself raise."""
    runner.write_scenes()
    results = {}
    for name, frames in SCENES:
        if only and name not in only:
            continue
        frames = frames_override or frames
        log, seconds = runner.run_scene(name, frames)
        report = parse_report(log)
        for block in ("Profiler", "Counts", "Sim"):
            if block not in report.blocks:
                raise ToolError("%s: the run printed no [%s] block" % (name, block))
        if report.frames.get("Counts") != frames:
            raise ToolError("%s: asked for %d frames, the [Counts] block is over %s" % (name, frames, report.frames.get("Counts")))
        results[name] = {"frames": frames, "log": log, "seconds": seconds, "report": report}
    return results


# --------------------------------------------------------------------------------------------
# Files
# --------------------------------------------------------------------------------------------

def read_json(path):
    with open(path, "r", encoding="utf-8") as handle:
        return json.load(handle)


def write_json(path, document):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(document, handle, indent=2)
        handle.write("\n")


def machine_id(args):
    machine = args.machine or os.environ.get("SUPERSONIC_MACHINE") or ""
    if machine and not re.fullmatch(r"[A-Za-z0-9._-]+", machine):
        raise ToolError("machine id %r: letters, digits, dot, dash and underscore only (it becomes a file name)" % machine)
    return machine


def cpu_description():
    try:
        if sys.platform.startswith("linux"):
            with open("/proc/cpuinfo", "r", encoding="utf-8", errors="replace") as handle:
                for line in handle:
                    if line.lower().startswith("model name"):
                        return line.split(":", 1)[1].strip()
        if sys.platform == "darwin":
            return subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, check=True).stdout.decode().strip()
    except (OSError, subprocess.CalledProcessError):
        pass
    return os.environ.get("PROCESSOR_IDENTIFIER") or platform.processor() or "unknown"


def compiler_description(exe):
    """The compiler the tree was configured with, best effort, from its CMake cache and compiler file."""
    base = os.path.dirname(os.path.abspath(exe))
    for directory in (base, os.path.dirname(base)):
        cache = os.path.join(directory, "CMakeCache.txt")
        if not os.path.isfile(cache):
            continue
        compiler = "unknown"
        with open(cache, "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                if line.startswith("CMAKE_CXX_COMPILER:"):
                    compiler = line.split("=", 1)[1].strip()
        detail = ""
        cmake_files = os.path.join(directory, "CMakeFiles")
        if os.path.isdir(cmake_files):
            for entry in sorted(os.listdir(cmake_files)):
                path = os.path.join(cmake_files, entry, "CMakeCXXCompiler.cmake")
                if os.path.isfile(path):
                    with open(path, "r", encoding="utf-8", errors="replace") as handle:
                        text = handle.read()
                    ident = re.search(r'set\(CMAKE_CXX_COMPILER_ID "([^"]*)"\)', text)
                    version = re.search(r'set\(CMAKE_CXX_COMPILER_VERSION "([^"]*)"\)', text)
                    if ident and version:
                        detail = " (%s %s)" % (ident.group(1), version.group(1))
                    break
        return compiler + detail
    return "unknown"


def build_of(exe, engine_build):
    """The build type: the CMake cache beside the binary when it says (a single-config tree), else what the engine itself prints in
    the [Profiler] header ("release" or "debug"). A multi-config tree (Visual Studio: build/Release/SupersonicEngine.exe) keeps its
    cache one level up with no CMAKE_BUILD_TYPE in it, so the cache alone would read "unknown" on the owner's laptops."""
    described = fixtures.build_description(exe) if exe else "unknown"
    if described != "unknown":
        return described
    return engine_build or "unknown"


def baseline_path(machine, baseline_dir):
    return os.path.join(baseline_dir, machine + ".json")


def scene_baseline(result, window, report):
    entry = {"frames": result["frames"], "window": window,
             "counts": {name: dict(row) for name, row in rows_of(report, "Counts").items()},
             "sim": {name: dict(row) for name, row in rows_of(report, "Sim").items()},
             "cpuMs": {"zones": {zone: dict(row) for zone, row in report.profiler.items()}},
             "gpuMs": {"zones": {zone: dict(row) for zone, row in report.gpu.items()}} if report.gpu else None}
    return entry


# --------------------------------------------------------------------------------------------
# Commands
# --------------------------------------------------------------------------------------------

def parse_only(text):
    if not text:
        return None
    names = [part.strip() for part in text.split(",") if part.strip()]
    known = [name for name, _ in SCENES]
    for name in names:
        if name not in known:
            raise ToolError("no scene named %s (the scenes are %s)" % (name, ", ".join(known)))
    return names


def make_runner(args, workdir):
    exe = fixtures.find_engine(args.exe)
    bench = find_bench(args.bench, exe)
    return RealRunner(exe, bench, workdir, args.engine_arg)


def summarise(results, out):
    for name, result in results.items():
        report = result["report"]
        counts = rows_of(report, "Counts")
        sim = rows_of(report, "Sim")
        print("%-15s %3d frames in %5.1f s: drawn %s, draw calls %s, binds %s/%s/%s; bodies %s, pairs %s, transforms %s, animators %s"
              % (name, result["frames"], result["seconds"], counts["Drawables drawn"]["median"], counts["Draw calls"]["median"],
                 counts["Pipeline binds"]["median"], counts["Mesh binds"]["median"], counts["Material binds"]["median"],
                 sim["Colliders"]["median"], sim["Broadphase pairs"]["median"], sim["Transforms resolved"]["median"],
                 sim["Animators advanced"]["median"]), file=out)


def cmd_run(args, runner=None, out=None):
    out = out or sys.stdout
    only = parse_only(args.only)
    with contextlib.ExitStack() as stack:
        if runner is None:
            workdir = stack.enter_context(_tempdir())
            runner = make_runner(args, workdir)
        results = run_scenes(runner, only)
        summarise(results, out)
        if args.json:
            write_json(args.json, {name: {"frames": r["frames"], "seconds": r["seconds"],
                                          "counts": rows_of(r["report"], "Counts"), "sim": rows_of(r["report"], "Sim"),
                                          "cpuMs": r["report"].profiler, "gpuMs": r["report"].gpu}
                                   for name, r in results.items()})
    return 0


def cmd_check(args, runner=None, out=None, err=None):
    out = out or sys.stdout
    err = err or sys.stderr
    only = parse_only(args.only)
    counts_path = args.counts_file or COUNTS_FILE
    if not os.path.isfile(counts_path):
        raise ToolError("no counts file at %s" % counts_path)
    counts = read_json(counts_path)
    engine_section = (counts.get("engine") or {}).get("scenes")
    if not isinstance(engine_section, dict) or not engine_section:
        raise ToolError("%s has no \"engine\" section: nothing to check against. Record one on a machine you trust with "
                        "`tools/speed.py record --counts` (and say why in the commit)" % counts_path)

    machine = machine_id(args)
    baseline = None
    if machine:
        path = baseline_path(machine, args.baseline_dir)
        if os.path.isfile(path):
            baseline = read_json(path)
        else:
            print("speed: no baseline for machine \"%s\" (%s): milliseconds are not compared. Record one with "
                  "`tools/speed.py record --machine %s`." % (machine, path, machine), file=out)
    else:
        print("speed: no machine id (--machine or SUPERSONIC_MACHINE): milliseconds are not compared.", file=out)

    with contextlib.ExitStack() as stack:
        if runner is None:
            runner = make_runner(args, stack.enter_context(_tempdir()))
        results = run_scenes(runner, only)

    summarise(results, out)
    failures = []
    warnings = []
    for name, result in results.items():
        failures += compare_counts(name, engine_section.get(name), result["report"], result["frames"])
        if baseline is not None:
            warnings += compare_ms(name, (baseline.get("scenes") or {}).get(name), result["report"])
    for warning in warnings:
        print("WARNING (ms, not a failure): %s" % warning, file=out)
    # An entry the file holds for a scene this run did not produce (renamed, or dropped from SCENES) is compared with nothing,
    # which is how a check goes on passing for ever over a scene it no longer looks at. Said, as test_speed's comparator says it,
    # unless the run was narrowed on purpose with --only.
    if not only:
        for name in engine_section:
            if name not in results:
                print("WARNING (not a failure): %s has an entry for \"%s\", a scene this run did not produce (renamed, or removed "
                      "from tools/speed.py's SCENES?): nothing was compared with it" % (counts_path, name), file=out)
    if failures:
        for failure in failures:
            print("FAIL: %s" % failure, file=err)
        print("speed: %d count(s) differ from %s. A count is a property of the engine's work, not of the machine: find what "
              "moved it. If the engine now does different work ON PURPOSE, re-record with `tools/speed.py record --counts "
              "--replace-counts` and say why in the commit and in UPGRADING.md." % (len(failures), counts_path), file=err)
        return 1
    print("speed: the [Counts] and [Sim] blocks of %d scene(s) equal %s exactly%s."
          % (len(results), counts_path, "" if not warnings else "; %d zone(s) are slower than this machine's baseline (warned only)" % len(warnings)),
          file=out)
    return 0


def cmd_record(args, runner=None, out=None):
    out = out or sys.stdout
    only = parse_only(args.only)
    machine = machine_id(args)
    if not machine and not args.counts:
        raise ToolError("record needs a machine id (--machine, or SUPERSONIC_MACHINE: radeon-780m, rtx-3060-laptop, "
                        "cloud-lavapipe) to name the baseline file, or --counts for the counts file alone; nothing was written")
    with contextlib.ExitStack() as stack:
        if runner is None:
            runner = make_runner(args, stack.enter_context(_tempdir()))
        results = run_scenes(runner, only)
        allocations = runner.allocations()
        any_log = next(iter(results.values()))["log"]
        engine_build = next(iter(results.values()))["report"].build
        try:
            device = runner.device(any_log)
        except ToolError:
            device = None
        exe = getattr(runner, "exe", None)

    summarise(results, out)

    if args.counts:
        if only:
            raise ToolError("--counts records every scene at once: it cannot be combined with --only")
        path = args.counts_file or COUNTS_FILE
        document = read_json(path) if os.path.isfile(path) else {"format": 1}
        existing = document.get("engine")
        if existing and not args.replace_counts:
            raise ToolError("%s already has an \"engine\" section: refusing to replace it (a counts file that is re-recorded "
                            "whenever a run disagrees is no check). Pass --replace-counts for a move that is meant, and say "
                            "why in the commit and in UPGRADING.md. Nothing was written." % path)
        document["engine"] = {"window": WINDOW,
                              "scenes": {name: counts_entry(result["report"], result["frames"]) for name, result in results.items()}}
        write_json(path, document)
        print("speed: wrote the \"engine\" section of %s (%d scene(s))" % (path, len(results)), file=out)

    if machine:
        path = baseline_path(machine, args.baseline_dir)
        existing = read_json(path) if os.path.isfile(path) else None
        scenes = dict((existing or {}).get("scenes") or {}) if only else {}
        for name, result in results.items():
            scenes[name] = scene_baseline(result, WINDOW, result["report"])
        document = {
            "format": FORMAT,
            "machine": machine,
            "gpu": device,
            "cpu": cpu_description(),
            "os": platform.platform(),
            "compiler": compiler_description(exe) if exe else "unknown",
            "build": build_of(exe, engine_build),
            "engine": fixtures.engine_commit(),
            "python": platform.python_version(),
            "allocations": allocations,
            "scenes": scenes,
        }
        write_json(path, document)
        print("speed: wrote %s" % path, file=out)
    return 0


# --------------------------------------------------------------------------------------------
# The tool's own control
# --------------------------------------------------------------------------------------------

@contextlib.contextmanager
def _tempdir():
    path = tempfile.mkdtemp(prefix="speed-")
    try:
        yield path
    finally:
        shutil.rmtree(path, ignore_errors=True)


# What a run of the engine prints, as src/core/RunReport.cpp makes it (the same literals test_speed pins). The numbers are made up
# and the shape is the real one.
CANNED = """[SupersonicApp] Starting Main 3D Game Loop...
[Profiler] CPU cost per frame over 60 frame(s), median and worst (release):
  Physics: 0.031408 ms (worst 0.063598 on frame 39)
  Transform: 0.010992 ms (worst 0.032979 on frame 30)
  Scene Record: 78.0197 ms (worst 371.173 on frame 1)
  Queue Drain: 0 ms (worst 18.5345 on frame 1)
[Counts] Per frame over 60 frame(s), median and worst:
  Drawables drawn: 9 (worst 9)
  Drawables culled: 1 (worst 1)
  Draw calls: 11 (worst 11)
  Particles: 5 (worst 10)
  Shadow casters: 36 (worst 48)
[Sim] Per frame over 60 frame(s), median and worst:
  Colliders: 4 (worst 4)
  Awake bodies: 2 (worst 2)
  Physics steps: 1 (worst 1)
  Broadphase pairs: 0 (worst 2)
  Transform passes: 2 (worst 2)
  Transforms resolved: 30 (worst 30)
[Gpu] GPU time per frame over 58 frame(s) with a timestamp read, median and worst:
  Shadow: 0.25 ms (worst 0.5 on frame 12)
  Scene: 4 ms (worst 5 on frame 9)
  Post: 0 ms (worst 0 on frame 3)
  Overlay: 0 ms (worst 0 on frame 3)
  UI: 0.125 ms (worst 0.25 on frame 3)
  Total: 8 ms (worst 10 on frame 9)
[SupersonicApp] Window close requested. Waiting for GPU idle...
"""


class Selftest:
    def __init__(self):
        self.checks = 0
        self.failures = []

    def check(self, condition, message):
        self.checks += 1
        if not condition:
            self.failures.append(message)
            print("  FAIL %s" % message, file=sys.stderr)

    def raises(self, function, fragment, message):
        self.checks += 1
        try:
            function()
        except ToolError as error:
            if fragment in str(error):
                return
            self.failures.append("%s (raised %r, wanted %r)" % (message, str(error), fragment))
        else:
            self.failures.append("%s (nothing was raised)" % message)
        print("  FAIL %s" % self.failures[-1], file=sys.stderr)


class FakeRunner:
    """Stands in for the engine: every scene prints `text`, with the frame count the tool asked for."""

    def __init__(self, text=CANNED, per_scene=None, allocations=None):
        self.text = text
        self.per_scene = per_scene or {}
        self.allocation_result = allocations
        self.exe = None
        self.asked = []

    def write_scenes(self):
        pass

    def run_scene(self, name, frames):
        self.asked.append((name, frames))
        text = self.per_scene.get(name, self.text)
        text = re.sub(r"over \d+ frame\(s\), median and worst \(", "over %d frame(s), median and worst (" % frames, text)
        text = re.sub(r"\[Counts\] Per frame over \d+ frame", "[Counts] Per frame over %d frame" % frames, text)
        text = re.sub(r"\[Sim\] Per frame over \d+ frame", "[Sim] Per frame over %d frame" % frames, text)
        return text + "[GameRuntime] Running as a packaged game\n", 0.5

    def allocations(self):
        return self.allocation_result

    def device(self, log):
        return {"selected": "Fake GPU", "vulkan": "1.3.0", "driver": 1, "offered": []}


def _args(**overrides):
    values = dict(only=None, machine=None, counts=False, counts_file=None, replace_counts=False, baseline_dir=BASELINE_DIR,
                  json=None, exe=None, bench=None, engine_arg=[])
    values.update(overrides)
    return argparse.Namespace(**values)


def _entry_from(text, frames):
    return counts_entry(parse_report(text), frames)


def selftest_pure(t):
    # ---- the parser holds the real text ----
    report = parse_report(CANNED)
    t.check(report.build == "release", "the build configuration is read from the [Profiler] header")
    t.check(report.frames == {"Profiler": 60, "Counts": 60, "Sim": 60, "Gpu": 58}, "frame counts: %r" % report.frames)
    t.check(report.profiler["Physics"] == {"median": 0.031408, "worst": 0.063598, "worstFrame": 39}, "a zone row")
    t.check(report.profiler["Queue Drain"]["median"] == 0.0, "a zone with a zero median")
    t.check(report.counts["Particles"] == {"median": 5, "worst": 10}, "a counts row keeps median and worst apart")
    t.check(report.sim["Broadphase pairs"] == {"median": 0, "worst": 2}, "a sim row with a zero median")
    t.check(report.gpu["Scene"] == {"median": 4.0, "worst": 5.0, "worstFrame": 9}, "a gpu row")
    t.check("SupersonicApp" not in str(report.counts), "log lines outside the blocks are not rows")

    # A block ends at the next line that is not indented, so [Sim] never leaks into [Counts] (verify-frames.sh's own rule), and an
    # indented line that follows a log line is not a row of the block before it.
    t.check("Colliders" not in report.counts and "Drawables drawn" not in report.sim, "blocks do not leak into each other")
    stray = parse_report(CANNED + "  Scene: 99 ms (worst 99 on frame 1)\n")
    t.check(stray.gpu["Scene"]["median"] == 4.0, "an indented line after a log line belongs to no block")
    reordered = parse_report(CANNED.replace("[Gpu]", "[Gpu]").replace("[Sim]", "[Zim]"))
    t.check("Transform passes" not in reordered.sim, "a header this tool does not know ends the block before it")

    # ---- an absent row is zero only after the sentinel ----
    counts = rows_of(report, "Counts")
    t.check(counts["Blended drawables"] == {"median": 0, "worst": 0} and counts["Dropped draws"]["worst"] == 0,
            "rows the block left out read as zero once the sentinel was seen")
    t.check(set(counts) == set(COUNTS_ROWS) and set(rows_of(report, "Sim")) == set(SIM_ROWS), "every known row is present")
    no_sentinel = CANNED.replace("  Drawables drawn: 9 (worst 9)\n", "")
    t.raises(lambda: rows_of(parse_report(no_sentinel), "Counts"), "Drawables drawn",
             "a [Counts] block without its sentinel fails (a scene that draws nothing)")
    no_sim_sentinel = CANNED.replace("  Transform passes: 2 (worst 2)\n", "")
    t.raises(lambda: rows_of(parse_report(no_sim_sentinel), "Sim"), "Transform passes", "a [Sim] block without its sentinel fails")
    only_counts = CANNED[:CANNED.index("[Sim]")] + CANNED[CANNED.index("[Gpu]"):]
    t.raises(lambda: rows_of(parse_report(only_counts), "Sim"), "no [Sim] block", "a run with no [Sim] block fails")
    unknown_row = CANNED.replace("  Physics steps: 1 (worst 1)\n", "  Physics steps: 1 (worst 1)\n  Frobnicators: 1 (worst 1)\n")
    t.raises(lambda: rows_of(parse_report(unknown_row), "Sim"), "Frobnicators", "a row this tool does not know fails loudly")

    # ---- the comparison holds exactly, and every row can fail it ----
    entry = _entry_from(CANNED, 60)
    t.check(compare_counts("s", entry, report, 60) == [], "a run equals its own entry")
    t.check(any("frames" in f for f in compare_counts("s", entry, report, 61)), "another number of frames is refused")
    t.check(any("no entry" in f for f in compare_counts("s", None, report, 60)), "a scene with no entry fails")
    for block, rows in (("counts", COUNTS_ROWS), ("sim", SIM_ROWS)):
        for row in rows:
            for field in (["median"] if block == "counts" else ["median", "worst"]):
                mutated = json.loads(json.dumps(entry))
                mutated[block][row][field] += 1
                failures = compare_counts("scene", mutated, report, 60)
                t.check(any(row in f and "scene" in f for f in failures),
                        "%s %s %s moved by one is not noticed (%r)" % (block, row, field, failures))
    t.check(compare_counts("s", json.loads(json.dumps(dict(entry, counts=dict(entry["counts"], **{"Particles": {"median": 5, "worst": 99}})))),
                           report, 60) == [], "a [Counts] worst is information, not a check (the first frame may differ)")
    dropped = CANNED.replace("  Shadow casters: 36 (worst 48)\n", "  Shadow casters: 36 (worst 48)\n  Dropped draws: 0 (worst 3)\n")
    refused = compare_counts("s", entry, parse_report(dropped), 60)
    t.check(any("REFUSED" in f for f in refused) and any("Dropped draws" in f for f in refused),
            "a frame that dropped draws fails, whatever the file says")

    # ---- milliseconds only warn ----
    baseline_entry = {"cpuMs": {"zones": {"Physics": {"median": 0.0157}, "Scene Record": {"median": 78.0}, "Transform": {"median": 0.011}}}}
    warned = compare_ms("s", baseline_entry, report)
    t.check(len(warned) == 0, "a 2x regression of 0.016 ms is under the absolute floor: %r" % warned)
    slow = {"cpuMs": {"zones": {"Scene Record": {"median": 30.0}}}}
    warned = compare_ms("s", slow, report)
    t.check(len(warned) == 1 and "Scene Record" in warned[0], "2.6x and 48 ms more warns, naming the zone: %r" % warned)
    t.check(compare_ms("s", None, report) == [] and compare_ms("s", {}, report) == [], "no baseline entry, no warning")
    near = {"cpuMs": {"zones": {"Scene Record": {"median": 70.0}}}}
    t.check(compare_ms("s", near, report) == [], "1.11x is not a regression")


def selftest_commands(t):
    """check, record and run end to end with a fake engine and files in a scratch directory: exit codes, and what gets written."""
    with _tempdir() as scratch:
        counts_path = os.path.join(scratch, "counts.json")
        baselines = os.path.join(scratch, "baselines")

        # Every scene prints its OWN numbers (a different Colliders and Draw calls each), and the file holds each scene's own
        # entry. With one text for all four, a check that skipped a scene, or compared every scene with one scene's entry, would
        # pass exactly as the whole one does: two mutants of this tool did.
        per_scene = {name: CANNED.replace("Colliders: 4", "Colliders: %d" % (4 + index)).replace("Draw calls: 11", "Draw calls: %d" % (11 + index))
                     for index, (name, _) in enumerate(SCENES)}
        # FakeRunner honours the frames the tool asks for, so give the file's entries the tool's own frame counts.
        document = {"format": 1, "engine": {"window": WINDOW, "scenes": {}}}
        for name, frames in SCENES:
            document["engine"]["scenes"][name] = _entry_from(per_scene[name], frames)
        write_json(counts_path, document)
        t.check(len({json.dumps(entry, sort_keys=True) for entry in document["engine"]["scenes"].values()}) == len(SCENES),
                "the four scenes' entries are four different entries")

        def run_check(runner, **overrides):
            out, err = io.StringIO(), io.StringIO()
            try:
                code = cmd_check(_args(counts_file=counts_path, baseline_dir=baselines, **overrides), runner=runner, out=out, err=err)
            except ToolError as error:
                return 1, out.getvalue(), err.getvalue() + str(error)
            return code, out.getvalue(), err.getvalue()

        def fake(**overrides):
            return FakeRunner(per_scene=dict(per_scene, **overrides.pop("per_scene", {})), **overrides)

        code, out, err = run_check(fake())
        t.check(code == 0, "check passes against a file that matches: exit %d, %s" % (code, err))
        t.check("equal" in out and "no machine id" in out, "and says what it compared and that ms were not")
        t.check("WARNING" not in out, "and a file with exactly the four scenes' entries warns of nothing: %r" % out)

        # One number moved in the file, in each scene in turn: exit 1, naming that scene and the row and no other scene.
        for name, _ in SCENES:
            moved = read_json(counts_path)
            moved["engine"]["scenes"][name]["sim"]["Colliders"]["median"] += 1
            moved_path = os.path.join(scratch, "moved.json")
            write_json(moved_path, moved)
            out_, err_ = io.StringIO(), io.StringIO()
            code = cmd_check(_args(counts_file=moved_path, baseline_dir=baselines), runner=fake(), out=out_, err=err_)
            others = [other for other, _ in SCENES if other != name and (other + ":") in err_.getvalue()]
            t.check(code == 1 and (name + ": [Sim] \"Colliders\"") in err_.getvalue() and not others,
                    "check exits 1 when one number of %s moved, naming it and no other scene: %d %r" % (name, code, err_.getvalue()))

        # A file entry for a scene this run did not produce is said, not silently compared with nothing; --only narrows on purpose.
        ghost = read_json(counts_path)
        ghost["engine"]["scenes"]["ghost_scene"] = ghost["engine"]["scenes"]["lit2d"]
        ghost_path = os.path.join(scratch, "ghost.json")
        write_json(ghost_path, ghost)
        out_, err_ = io.StringIO(), io.StringIO()
        code = cmd_check(_args(counts_file=ghost_path, baseline_dir=baselines), runner=fake(), out=out_, err=err_)
        t.check(code == 0 and "ghost_scene" in out_.getvalue() and "WARNING" in out_.getvalue(),
                "an entry for a scene the run did not produce warns and does not fail: %d %r" % (code, out_.getvalue()))
        out_, err_ = io.StringIO(), io.StringIO()
        code = cmd_check(_args(counts_file=ghost_path, baseline_dir=baselines, only="lit2d"), runner=fake(), out=out_, err=err_)
        t.check(code == 0 and "ghost_scene" not in out_.getvalue(), "and --only, which narrows on purpose, does not warn of the scenes it left out")

        # A run that dropped draws fails even though the file says nothing about it.
        dropped = per_scene["lit2d"].replace("  Shadow casters: 36 (worst 48)\n", "  Shadow casters: 36 (worst 48)\n  Dropped draws: 0 (worst 3)\n")
        code, out, err = run_check(fake(per_scene={"lit2d": dropped}))
        t.check(code == 1 and "REFUSED" in err, "a scene that dropped draws fails the check")

        # A file with no engine section: not a pass.
        write_json(os.path.join(scratch, "empty.json"), {"format": 1})
        t.raises(lambda: cmd_check(_args(counts_file=os.path.join(scratch, "empty.json")), runner=FakeRunner(), out=io.StringIO(), err=io.StringIO()),
                 "no \"engine\" section", "a counts file with no engine section is not a pass")

        # Milliseconds: a missing baseline says so and writes nothing; a baseline half the size warns and still exits 0.
        code, out, err = run_check(fake(), machine="no-such-machine")
        t.check(code == 0 and "no baseline for machine" in out and not os.path.exists(baselines),
                "a machine with no baseline: said, exit 0, nothing recorded")
        os.makedirs(baselines)
        faster = {"format": 1, "machine": "fast", "scenes": {name: {"cpuMs": {"zones": {"Scene Record": {"median": 30.0}}}} for name, _ in SCENES}}
        write_json(baseline_path("fast", baselines), faster)
        code, out, err = run_check(fake(), machine="fast")
        t.check(code == 0 and "WARNING (ms, not a failure)" in out and "Scene Record" in out,
                "a 2.6x slower zone only warns, and the exit is 0: %d %r" % (code, out[-300:]))

        # record: refuses without a machine, writes the file with one, and does not replace a counts file by itself.
        record_dir = os.path.join(scratch, "recorded")
        t.raises(lambda: cmd_record(_args(baseline_dir=record_dir), runner=FakeRunner(), out=io.StringIO()),
                 "needs a machine id", "record without a machine id refuses")
        t.check(not os.path.exists(record_dir), "and writes nothing")
        code = cmd_record(_args(machine="unit-test", baseline_dir=record_dir), runner=FakeRunner(allocations={"tc": {"s": {"physics": 1}}}),
                          out=io.StringIO())
        written = read_json(baseline_path("unit-test", record_dir))
        t.check(code == 0 and written["format"] == 1 and written["machine"] == "unit-test", "record writes format 1 for the machine")
        t.check(set(written["scenes"]) == {name for name, _ in SCENES}, "with every scene")
        scene = written["scenes"]["cubes_10k"]
        t.check(scene["frames"] == 300 and scene["window"] == WINDOW and scene["counts"]["Drawables drawn"]["median"] == 9,
                "frames, window and counts")
        t.check(scene["cpuMs"]["zones"]["Physics"]["median"] == 0.031408 and scene["gpuMs"]["zones"]["Scene"]["median"] == 4.0,
                "the zones' milliseconds and the gpu block")
        t.check(written["allocations"] == {"tc": {"s": {"physics": 1}}} and "p95" not in json.dumps(written),
                "allocations in, and no p95 anywhere")
        for key in ("gpu", "cpu", "os", "compiler", "build", "engine"):
            t.check(key in written, "the baseline records %s" % key)
        t.check(written["build"] == "release", "a build the cache cannot name (a multi-config tree, no engine path) is the engine's own "
                "word from its [Profiler] header, not \"unknown\": %r" % written["build"])
        t.check(build_of(None, None) == "unknown" and build_of(None, "debug") == "debug", "build_of: the engine's word, or unknown")
        no_gpu = CANNED[:CANNED.index("[Gpu]")] + "[SupersonicApp] Window close requested.\n"
        cmd_record(_args(machine="no-gpu", baseline_dir=record_dir), runner=FakeRunner(text=no_gpu), out=io.StringIO())
        t.check(read_json(baseline_path("no-gpu", record_dir))["scenes"]["lit2d"]["gpuMs"] is None, "a run without [Gpu] records null")

        counts_out = os.path.join(scratch, "fresh_counts.json")
        cmd_record(_args(counts=True, counts_file=counts_out, baseline_dir=record_dir), runner=FakeRunner(), out=io.StringIO())
        t.check(read_json(counts_out)["engine"]["scenes"]["lit2d"]["sim"]["Colliders"]["median"] == 4, "record --counts writes the engine section")
        before = open(counts_out, "r", encoding="utf-8").read()
        t.raises(lambda: cmd_record(_args(counts=True, counts_file=counts_out, baseline_dir=record_dir), runner=FakeRunner(per_scene={"cubes_10k": CANNED.replace("Colliders: 4", "Colliders: 5")}), out=io.StringIO()),
                 "refusing to replace", "record --counts will not replace an engine section that is there")
        t.check(open(counts_out, "r", encoding="utf-8").read() == before, "and leaves it as it was")
        cmd_record(_args(counts=True, replace_counts=True, counts_file=counts_out, baseline_dir=record_dir),
                   runner=FakeRunner(per_scene={"cubes_10k": CANNED.replace("Colliders: 4", "Colliders: 5")}), out=io.StringIO())
        t.check(read_json(counts_out)["engine"]["scenes"]["cubes_10k"]["sim"]["Colliders"]["median"] == 5, "--replace-counts does")

        t.raises(lambda: machine_id(_args(machine="../etc")), "letters, digits", "a machine id is a file name, not a path")

        # run: prints, writes the json when asked.
        out = io.StringIO()
        json_path = os.path.join(scratch, "run.json")
        t.check(cmd_run(_args(json=json_path), runner=FakeRunner(), out=out) == 0 and "cubes_10k" in out.getvalue(), "run prints a line per scene")
        t.check(read_json(json_path)["lit2d"]["counts"]["Drawables drawn"]["median"] == 9, "and writes the json")
        runner = FakeRunner()
        cmd_run(_args(only="lit2d,cubes_10k"), runner=runner, out=io.StringIO())
        t.check([name for name, _ in runner.asked] == ["cubes_10k", "lit2d"], "--only picks scenes, in the tool's order")
        t.raises(lambda: parse_only("nope"), "no scene named", "an unknown scene is refused")


def selftest_engine(t, args):
    """The real engine on the smallest scene: the check passes, and the same check against a file with one number moved fails."""
    with _tempdir() as scratch:
        runner = make_runner(args, scratch)
        runner.write_scenes()
        name, frames = "lit2d", 300
        log, _seconds = runner.run_scene(name, frames)
        report = parse_report(log)
        t.check("Sim" in report.blocks and "Counts" in report.blocks, "the real engine prints [Counts] and [Sim]")
        t.check(report.sim.get("Transform passes", {}).get("median") == 2, "and its [Sim] block says two transform passes a frame")
        t.check(report.counts.get("Drawables drawn", {}).get("median") == 2048, "and lit2d draws its 2048 quads")
        counts_path = os.path.join(scratch, "counts.json")
        engine = {"window": WINDOW, "scenes": {name: counts_entry(report, frames)}}
        write_json(counts_path, {"format": 1, "engine": engine})
        out, err = io.StringIO(), io.StringIO()
        code = cmd_check(_args(counts_file=counts_path, only=name, exe=args.exe, bench=args.bench, baseline_dir=os.path.join(scratch, "b")),
                         out=out, err=err)
        t.check(code == 0, "check passes on the real engine against its own recording: %s" % err.getvalue()[-300:])
        engine["scenes"][name]["sim"]["Colliders"]["median"] += 1
        engine["scenes"][name]["counts"]["Draw calls"]["median"] += 1
        write_json(counts_path, {"format": 1, "engine": engine})
        out, err = io.StringIO(), io.StringIO()
        code = cmd_check(_args(counts_file=counts_path, only=name, exe=args.exe, bench=args.bench, baseline_dir=os.path.join(scratch, "b")),
                         out=out, err=err)
        t.check(code == 1 and "Colliders" in err.getvalue() and "Draw calls" in err.getvalue(),
                "and fails, naming both rows, against a file with them moved by one: %d" % code)


def cmd_selftest(args):
    t = Selftest()
    selftest_pure(t)
    selftest_commands(t)
    if not args.no_engine:
        selftest_engine(t, args)
    print("speed selftest: %d checks, %d failed" % (t.checks, len(t.failures)))
    return 0 if not t.failures else 1


# --------------------------------------------------------------------------------------------

def relaunch_under_xvfb():
    """On Linux with nowhere to open a window, run the whole tool again under xvfb-run, once (as tools/fixtures.py does)."""
    if not sys.platform.startswith("linux"):
        return None
    if os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"):
        return None
    if os.environ.get("SUPERSONIC_SPEED_XVFB") == "1":
        raise ToolError("xvfb-run was started and there is still no DISPLAY")
    xvfb = shutil.which("xvfb-run")
    if not xvfb:
        raise ToolError("there is nowhere to open a window: no DISPLAY and no xvfb-run "
                        "(install xvfb, and mesa-vulkan-drivers for a software Vulkan device)")
    handle, status_path = tempfile.mkstemp(prefix="supersonic-speed-status-")
    os.close(handle)
    os.remove(status_path)
    env = dict(os.environ, SUPERSONIC_SPEED_XVFB="1", SUPERSONIC_SPEED_STATUS=status_path)
    try:
        code = subprocess.call([xvfb, "-a", sys.executable] + sys.argv, env=env)
        try:
            with open(status_path, "r") as status:
                return int(status.read().strip())
        except (OSError, ValueError):
            return code
    finally:
        if os.path.exists(status_path):
            os.remove(status_path)


def say_status(code):
    path = os.environ.get("SUPERSONIC_SPEED_STATUS")
    if path:
        with open(path, "w") as status:
            status.write(str(code))
    return code


def main(argv=None):
    parser = argparse.ArgumentParser(description="The speed alarm: counted exactly, timed per machine (see the file header).")
    sub = parser.add_subparsers(dest="command", required=True)

    def common(p):
        p.add_argument("--exe", help="the engine binary (default: build/SupersonicEngine and its neighbours)")
        p.add_argument("--bench", help="speed_bench (default: tools/bench/ beside the engine's tree)")
        p.add_argument("--only", help="comma-separated scene names")
        p.add_argument("--engine-arg", action="append", default=[],
                       help="an argument for every engine run (repeatable; write --engine-arg=--gpu-timers, with the equals sign)")
        p.add_argument("--baseline-dir", default=BASELINE_DIR, help=argparse.SUPPRESS)

    run = sub.add_parser("run", help="run the scenes and print what they did")
    common(run)
    run.add_argument("--json", help="also write the results here")
    run.set_defaults(function=cmd_run)

    check = sub.add_parser("check", help="compare the [Counts] and [Sim] blocks exactly with tools/speed/counts.json; warn on milliseconds")
    common(check)
    check.add_argument("--machine", help="this machine's id (default: SUPERSONIC_MACHINE)")
    check.add_argument("--counts-file", help="the counts file (default: tools/speed/counts.json)")
    check.set_defaults(function=cmd_check)

    record = sub.add_parser("record", help="write this machine's baseline (and, with --counts, the counts file's engine section)")
    common(record)
    record.add_argument("--machine", help="this machine's id (default: SUPERSONIC_MACHINE): radeon-780m, rtx-3060-laptop, cloud-lavapipe")
    record.add_argument("--counts", action="store_true", help="also write the \"engine\" section of the counts file (once)")
    record.add_argument("--counts-file", help="the counts file to write (default: tools/speed/counts.json)")
    record.add_argument("--replace-counts", action="store_true", help="replace an engine section that is there (a move that is meant)")
    record.set_defaults(function=cmd_record)

    selftest = sub.add_parser("selftest", help="prove the tool parses what the engine prints, can fail, and only warns on time")
    common(selftest)
    selftest.add_argument("--no-engine", action="store_true", help="only the parts that need no engine")
    selftest.set_defaults(function=cmd_selftest)

    args = parser.parse_args(argv)
    try:
        needs_engine = args.command in ("run", "check", "record") or (args.command == "selftest" and not args.no_engine)
        if needs_engine:
            relaunched = relaunch_under_xvfb()
            if relaunched is not None:
                return relaunched
        return say_status(args.function(args))
    except ToolError as error:
        print("speed: %s" % error, file=sys.stderr)
        return say_status(1)


if __name__ == "__main__":
    sys.exit(main())

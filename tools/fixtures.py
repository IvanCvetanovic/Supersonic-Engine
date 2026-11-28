#!/usr/bin/env python3
"""Fixture pictures: record, check and diff what the engine draws, keyed by the GPU that drew it.

The two reference scenes (AllPasses, MainScene) have one casting sun, two casting point
lights, no environment, no spot, no probe, no cut-out and no 2D light, so a picture gate
over them says nothing about the shader paths the next edits touch. tests/fixtures/ holds
nine small scenes that do exercise them (tests/fixtures/fixtures.json lists each and what
it covers); this tool renders them and the two reference scenes with the engine's own
capture path and compares pictures.

    tools/fixtures.py list
    tools/fixtures.py record   [--exe E] [--require-validation] [--only a,b] [--png-dir D]
    tools/fixtures.py check    [--exe E] [--require-validation] [--only a,b] [--png-dir D]
    tools/fixtures.py diff     --base E --new E [--arg=A]... [--base-arg=A]... [--new-arg=A]... [--region X0,Y0,X1,Y1]
    tools/fixtures.py diff     --base-dir D --new-dir D          (two folders of <name>.png)
    tools/fixtures.py selftest [--exe E]

WHAT A BASELINE IS. A lavapipe md5 is a same-machine oracle, not a portable golden: another
GPU, or the same one under another driver, rounds a filtered sample differently. So a
baseline file is keyed by the device that drew it - the SELECTED GPU's name and the Vulkan
version and driver number it reports, read from the engine's own log lines - and `check`
only compares against a file with its own key. No file for this device is "not checked"
(exit 77, what ctest calls Skipped), never a pass: a different Mesa is a new key, and a
repository holding only the cloud's baselines gates nothing on a laptop until it records.

WHAT `check` PROVES. Every fixture is rendered twice and the two PNGs must be byte for byte
equal with the same [Counts] block (repeatability: the only thing that does not pin a
driver), then the md5 must equal the recorded one. With --require-validation every run
must also have printed "[Engine] Clean exit with validation active.", the line src/main.cpp
prints only when the layers loaded: without it a run is "validation clean" in a build whose
layers are off, because nothing was looking.

THE PICTURE IS THE EDITOR'S VIEWPORT. The engine runs as the editor here (there is no
game.manifest), so a capture is the viewport panel, whose size follows the editor's layout:
755x389 at a 1280x720 window, 115x29 at 640x360. The size is recorded beside each md5, so a
panel change reads "size changed" and not as a render difference. Exit codes: 0 pass,
1 failure, 2 usage, 77 not checked.

Stdlib only, Python 3.8 or newer, run as `python` or `python3`.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CATALOGUE = os.path.join(ROOT, "tests", "fixtures", "fixtures.json")
BASELINE_DIR = os.path.join(ROOT, "tests", "fixtures", "baseline")

CLEAN_LINE = "[Engine] Clean exit with validation active."
EXIT_NOT_CHECKED = 77
RUN_TIMEOUT_SECONDS = 600


class ToolError(Exception):
    """A failure that is the tool's verdict, said in one message."""


# --------------------------------------------------------------------------------------------
# The catalogue
# --------------------------------------------------------------------------------------------

def load_catalogue(path=CATALOGUE):
    with open(path, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    if data.get("format") != 1:
        raise ToolError("%s: format %r, this tool reads format 1" % (path, data.get("format")))
    entries = []
    for kind in ("references", "fixtures"):
        for item in data.get(kind, []):
            for key in ("name", "scene", "frames", "window"):
                if key not in item:
                    raise ToolError("%s: an entry of %s has no %r" % (path, kind, key))
            if not re.fullmatch(r"\d+x\d+", item["window"]):
                raise ToolError("%s: %s has window %r, expected WxH" % (path, item["name"], item["window"]))
            entry = dict(item)
            entry["reference"] = kind == "references"
            entry.setdefault("flags", [])
            entry.setdefault("covers", [])
            entry.setdefault("flips", [])
            entries.append(entry)
    names = [e["name"] for e in entries]
    if len(set(names)) != len(names):
        raise ToolError("%s: a name is used twice" % path)
    return entries


def select(entries, only):
    if not only:
        return entries
    wanted = [n for n in re.split(r"[,\s]+", only) if n]
    known = {e["name"] for e in entries}
    missing = [n for n in wanted if n not in known]
    if missing:
        raise ToolError("--only names %s, which the catalogue does not have (try: list)" % ", ".join(missing))
    return [e for e in entries if e["name"] in wanted]


# --------------------------------------------------------------------------------------------
# Running the engine
# --------------------------------------------------------------------------------------------

def relaunch_under_xvfb():
    """On Linux with nowhere to open a window, run the whole tool again under xvfb-run, once.

    One X server for the whole run rather than one per engine launch: about fifty launches. Returns None when
    there is a display (carry on), or the exit code of the run it made.

    The verdict does not travel through xvfb-run's exit status, because xvfb-run replaces it with its own
    (5, "problem while cleaning up temporary directory") whenever removing its scratch directory races the X
    server's exit, which turned a failing check into a different failure once. The child writes the code it
    meant to a file instead, and that file is what the parent returns.
    """
    if not sys.platform.startswith("linux"):
        return None
    if os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"):
        return None
    if os.environ.get("SUPERSONIC_FIXTURES_XVFB") == "1":
        raise ToolError("xvfb-run was started and there is still no DISPLAY")
    xvfb = shutil.which("xvfb-run")
    if not xvfb:
        raise ToolError("there is nowhere to open a window: no DISPLAY and no xvfb-run "
                        "(install xvfb, and mesa-vulkan-drivers for a software Vulkan device)")
    handle, status_path = tempfile.mkstemp(prefix="supersonic-fixtures-status-")
    os.close(handle)
    os.remove(status_path)
    env = dict(os.environ, SUPERSONIC_FIXTURES_XVFB="1", SUPERSONIC_FIXTURES_STATUS=status_path)
    try:
        code = subprocess.call([xvfb, "-a", sys.executable] + sys.argv, env=env)
        try:
            with open(status_path, "r") as status:
                meant = int(status.read().strip())
        except (OSError, ValueError):
            return code          # the child never got to say: its death, or xvfb-run's own failure, is the answer
        if meant != code:
            print("fixtures: xvfb-run exited %d although the tool finished with %d (its own cleanup failed); "
                  "the tool's answer stands." % (code, meant), file=sys.stderr)
        return meant
    finally:
        if os.path.exists(status_path):
            os.remove(status_path)


def say_status(code):
    """In the child of relaunch_under_xvfb: put the exit code where the parent will read it."""
    path = os.environ.get("SUPERSONIC_FIXTURES_STATUS")
    if path:
        with open(path, "w") as status:
            status.write(str(code))
    return code


def find_engine(explicit):
    if explicit:
        if not os.path.isfile(explicit):
            raise ToolError("no engine binary at %s" % explicit)
        return os.path.abspath(explicit)
    for candidate in ("build/SupersonicEngine", "build/Release/SupersonicEngine",
                      "build/Debug/SupersonicEngine", "build/SupersonicEngine.exe",
                      "build/Release/SupersonicEngine.exe", "build/Debug/SupersonicEngine.exe"):
        path = os.path.join(ROOT, candidate)
        if os.path.isfile(path):
            return path
    raise ToolError("no engine binary: build first, or pass --exe")


class Run:
    """One engine launch: its exit code, its output, and the PNG it wrote."""

    def __init__(self, entry, code, log, png_path, seconds):
        self.entry = entry
        self.code = code
        self.log = log
        self.png_path = png_path
        self.seconds = seconds

    def png_bytes(self):
        with open(self.png_path, "rb") as handle:
            return handle.read()


def run_engine(exe, entry, png_path, extra_args=(), scene=None):
    """Render `entry` once with the capture path every script of this repository uses."""
    command = [exe, "--hidden", "--frames", str(entry["frames"]), "--fixed-step",
               "--window", entry["window"], "--scene", scene or entry["scene"],
               "--screenshot", png_path] + list(entry["flags"]) + list(extra_args)
    if os.path.exists(png_path):
        os.remove(png_path)           # a stale file must never pass for this run's
    start = time.time()
    try:
        done = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=RUN_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        raise ToolError("%s: the engine did not finish in %d s" % (entry["name"], RUN_TIMEOUT_SECONDS))
    log = done.stdout.decode("utf-8", errors="replace")
    return Run(entry, done.returncode, log, png_path, time.time() - start)


def require_ran(run):
    """The engine must have exited 0 and written a picture, or the run says so with its log."""
    if run.code != 0 or not os.path.isfile(run.png_path) or os.path.getsize(run.png_path) == 0:
        tail = "\n".join(run.log.splitlines()[-25:])
        raise ToolError("%s: the engine failed (exit %d) or wrote no picture.\n%s"
                        % (run.entry["name"], run.code, tail))


def require_validation_line(run):
    """--require-validation: the engine exited cleanly, and said the layers were on."""
    if CLEAN_LINE not in run.log:
        raise ToolError(
            "%s: --require-validation: the engine exited cleanly but did not print \"%s\". Its validation "
            "layers were not loaded (a build with SUPERSONIC_ENABLE_VALIDATION off, or "
            "VK_LAYER_KHRONOS_validation not installed), so 'validation clean' would mean nothing here."
            % (run.entry["name"], CLEAN_LINE))


def counts_block(log):
    """The [Counts] block and nothing after it: what the frame drew, as draws and binds."""
    block = []
    inside = False
    for line in log.splitlines():
        if line.startswith("[Counts]"):
            inside = True
            block.append(line)
        elif inside and line.startswith("  "):
            block.append(line)
        else:
            inside = False
    return "\n".join(block)


def require_repeatable(first, second):
    """Two runs of one fixture with identical arguments: the same picture, byte for byte, and counts."""
    name = first.entry["name"]
    a, b = first.png_bytes(), second.png_bytes()
    if a != b:
        raise ToolError("%s: two runs wrote different pictures (md5 %s and %s). The renderer is not "
                        "repeatable on this machine: an uninitialised value, a pass that reads last "
                        "frame's contents, an order that depends on an address."
                        % (name, md5(a), md5(b)))
    ca, cb = counts_block(first.log), counts_block(second.log)
    if not ca:
        raise ToolError("%s: the run printed no [Counts] block, so there is nothing to compare there" % name)
    if ca != cb:
        raise ToolError("%s: two runs drew different counts:\n%s\n--- against ---\n%s" % (name, ca, cb))


def md5(data):
    return hashlib.md5(data).hexdigest()


# --------------------------------------------------------------------------------------------
# Which device drew it
# --------------------------------------------------------------------------------------------

def parse_device(log):
    """The SELECTED GPU, from the engine's own log lines (src/renderer/VulkanDevice.cpp).

    Not from every GPU the machine offers: on a laptop with two GPUs a key built from all of
    them would change with what is plugged in or enabled, while the selected one is what drew.
    The "GPU offered" lines are kept for information only.
    """
    selected = re.search(r"Selected Physical GPU: (.*?) \(Type: ", log)
    reported = re.search(r"The GPU reports Vulkan (\d+\.\d+\.\d+) \(driver (\d+)\)", log)
    if not selected or not reported:
        raise ToolError("the engine's log does not name the selected GPU and its driver (looked for "
                        "'Selected Physical GPU:' and 'The GPU reports Vulkan'): is this the engine?")
    offered = re.findall(r"GPU offered: (.*)", log)
    return {"selected": selected.group(1), "vulkan": reported.group(1), "driver": int(reported.group(2)),
            "offered": [line.strip() for line in offered]}


def signature(device):
    return "%s | Vulkan %s | driver %d" % (device["selected"], device["vulkan"], device["driver"])


def signature_key(sig):
    """A file name for a signature: lower case, letters and digits, one dash between the rest."""
    return re.sub(r"[^a-z0-9]+", "-", sig.lower()).strip("-")


def baseline_path(sig, baseline_dir):
    return os.path.join(baseline_dir, signature_key(sig) + ".json")


def engine_commit():
    """The commit the scenes and the tool are at; '+dirty' when a tracked file differs from it."""
    try:
        head = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, check=True).stdout.decode().strip()
        dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True).stdout.strip()
        return head + ("+dirty" if dirty else "")
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def build_description(exe):
    """The build type read from the CMake cache beside the binary, when there is one."""
    cache = os.path.join(os.path.dirname(exe), "CMakeCache.txt")
    kind = "unknown"
    try:
        with open(cache, "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                if line.startswith("CMAKE_BUILD_TYPE:"):
                    kind = line.split("=", 1)[1].strip() or "unknown"
    except OSError:
        pass
    return kind


# --------------------------------------------------------------------------------------------
# PNG: just enough of it for what stb writes (8-bit RGBA, no interlace), and a writer for the self-test
# --------------------------------------------------------------------------------------------

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _chunks(data):
    if data[:8] != PNG_SIGNATURE:
        raise ToolError("not a PNG file")
    position = 8
    while position + 8 <= len(data):
        length, kind = struct.unpack(">I4s", data[position:position + 8])
        yield kind, data[position + 8:position + 8 + length]
        position += 12 + length


def png_size(data):
    """Width and height from the IHDR alone: no decode, so cheap enough for every md5 mismatch."""
    for kind, body in _chunks(data):
        if kind == b"IHDR":
            return struct.unpack(">II", body[:8])
    raise ToolError("a PNG with no IHDR")


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _unfilter(kind, row, previous, bpp):
    out = bytearray(row)
    n = len(out)
    if kind == 0:
        pass
    elif kind == 1:
        for i in range(bpp, n):
            out[i] = (out[i] + out[i - bpp]) & 255
    elif kind == 2:
        out = bytearray((x + y) & 255 for x, y in zip(row, previous))
    elif kind == 3:
        for i in range(n):
            left = out[i - bpp] if i >= bpp else 0
            out[i] = (out[i] + ((left + previous[i]) >> 1)) & 255
    elif kind == 4:
        for i in range(n):
            left = out[i - bpp] if i >= bpp else 0
            upleft = previous[i - bpp] if i >= bpp else 0
            out[i] = (out[i] + _paeth(left, previous[i], upleft)) & 255
    else:
        raise ToolError("PNG row filter %d is not one of the five" % kind)
    return out


def decode_png(data):
    """(width, height, rows) with each row a bytearray of RGBA bytes. 8-bit RGBA or RGB, no interlace."""
    width = height = None
    depth = colour = interlace = None
    pieces = []
    for kind, body in _chunks(data):
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", body[:13])
        elif kind == b"IDAT":
            pieces.append(body)
    if width is None or not pieces:
        raise ToolError("a PNG with no IHDR or no IDAT")
    if depth != 8 or colour not in (2, 6) or interlace != 0:
        raise ToolError("only 8-bit RGB or RGBA PNGs without interlace are read (got depth %s, colour type %s, "
                        "interlace %s)" % (depth, colour, interlace))
    bpp = 4 if colour == 6 else 3
    raw = zlib.decompress(b"".join(pieces))
    stride = width * bpp
    if len(raw) != height * (stride + 1):
        raise ToolError("the PNG's data is %d bytes, expected %d" % (len(raw), height * (stride + 1)))
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        base = y * (stride + 1)
        row = _unfilter(raw[base], raw[base + 1:base + 1 + stride], previous, bpp)
        previous = row
        if bpp == 3:
            rgba = bytearray(width * 4)
            for x in range(width):
                rgba[4 * x:4 * x + 3] = row[3 * x:3 * x + 3]
                rgba[4 * x + 3] = 255
            row = rgba
        rows.append(row)
    return width, height, rows


def encode_png(width, height, rows, filters=None):
    """An RGBA PNG. `filters` picks each row's filter (0 to 4) so the self-test can exercise all five."""
    def chunk(kind, body):
        crc = zlib.crc32(kind + body) & 0xFFFFFFFF
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", crc)

    raw = bytearray()
    previous = bytearray(width * 4)
    for y, row in enumerate(rows):
        kind = (filters[y % len(filters)] if filters else 0)
        out = bytearray(len(row))
        for i in range(len(row)):
            left = row[i - 4] if i >= 4 else 0
            up = previous[i]
            upleft = previous[i - 4] if i >= 4 else 0
            if kind == 0:
                predicted = 0
            elif kind == 1:
                predicted = left
            elif kind == 2:
                predicted = up
            elif kind == 3:
                predicted = (left + up) >> 1
            else:
                predicted = _paeth(left, up, upleft)
            out[i] = (row[i] - predicted) & 255
        raw.append(kind)
        raw.extend(out)
        previous = row
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (PNG_SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) +
            chunk(b"IEND", b""))


# --------------------------------------------------------------------------------------------
# Comparing pictures
# --------------------------------------------------------------------------------------------

class Diff:
    """How two pictures differ: pixels that differ in any channel, where, and by how much."""

    def __init__(self):
        self.size_a = self.size_b = None
        self.size_differs = False
        self.pixels = 0
        self.total = 0
        self.bbox = None          # (x0, y0, x1, y1), inclusive
        self.max_delta = 0
        self.inside = self.outside = None

    @property
    def identical(self):
        return not self.size_differs and self.pixels == 0

    def describe(self):
        if self.size_differs:
            return "the pictures are different sizes: %dx%d against %dx%d" % (self.size_a + self.size_b)
        if self.pixels == 0:
            return "identical"
        text = "%d of %d pixels differ (%.3f%%), bounding box (%d,%d)-(%d,%d), max channel delta %d" % (
            (self.pixels, self.total, 100.0 * self.pixels / self.total) + self.bbox + (self.max_delta,))
        if self.inside is not None:
            text += "; %d inside the expected region, %d outside it" % (self.inside, self.outside)
        return text


def diff_pictures(png_a, png_b, region=None):
    """Compare two PNGs pixel by pixel. `region` is (x0, y0, x1, y1), inclusive, for an inside/outside count."""
    result = Diff()
    result.size_a, result.size_b = png_size(png_a), png_size(png_b)
    result.size_differs = result.size_a != result.size_b
    if result.size_differs:
        return result
    if png_a == png_b:
        result.total = result.size_a[0] * result.size_a[1]
        if region is not None:
            result.inside = result.outside = 0
        return result
    width, height, rows_a = decode_png(png_a)
    _, _, rows_b = decode_png(png_b)
    result.total = width * height
    if region is not None:
        result.inside = result.outside = 0
    x0 = y0 = x1 = y1 = None
    for y in range(height):
        ra, rb = rows_a[y], rows_b[y]
        if ra == rb:
            continue
        for x in range(width):
            o = 4 * x
            if ra[o:o + 4] == rb[o:o + 4]:
                continue
            result.pixels += 1
            delta = max(abs(ra[o + c] - rb[o + c]) for c in range(4))
            if delta > result.max_delta:
                result.max_delta = delta
            if x0 is None:
                x0 = x1 = x
                y0 = y1 = y
            else:
                x0, x1 = min(x0, x), max(x1, x)
                y0, y1 = min(y0, y), max(y1, y)
            if region is not None:
                if region[0] <= x <= region[2] and region[1] <= y <= region[3]:
                    result.inside += 1
                else:
                    result.outside += 1
    if result.pixels:
        result.bbox = (x0, y0, x1, y1)
    return result


# --------------------------------------------------------------------------------------------
# Baselines
# --------------------------------------------------------------------------------------------

def read_baseline(path):
    with open(path, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    if data.get("format") != 1:
        raise ToolError("%s: format %r, this tool reads format 1" % (path, data.get("format")))
    return data


def render_pair(exe, entry, workdir, require_validation, extra_args=()):
    """Render an entry twice; both must run, be validated when asked, and match each other."""
    first = run_engine(exe, entry, os.path.join(workdir, entry["name"] + ".a.png"), extra_args)
    require_ran(first)
    second = run_engine(exe, entry, os.path.join(workdir, entry["name"] + ".b.png"), extra_args)
    require_ran(second)
    if require_validation:
        require_validation_line(first)
        require_validation_line(second)
    require_repeatable(first, second)
    return first, second


def keep_png(png_dir, name, data):
    if png_dir:
        os.makedirs(png_dir, exist_ok=True)
        with open(os.path.join(png_dir, name + ".png"), "wb") as handle:
            handle.write(data)


# --------------------------------------------------------------------------------------------
# record
# --------------------------------------------------------------------------------------------

def cmd_record(args):
    exe = find_engine(args.exe)
    entries = select(load_catalogue(args.catalogue), args.only)
    workdir = tempfile.mkdtemp(prefix="supersonic-fixtures-")
    try:
        device = None
        results = {}
        validated = True
        for entry in entries:
            first, second = render_pair(exe, entry, workdir, args.require_validation)
            this_device = parse_device(first.log)
            if device is None:
                device = this_device
            elif signature(this_device) != signature(device):
                raise ToolError("%s drew on %s, the others on %s: one recording is one device"
                                % (entry["name"], signature(this_device), signature(device)))
            validated = validated and CLEAN_LINE in first.log and CLEAN_LINE in second.log
            data = first.png_bytes()
            keep_png(args.png_dir, entry["name"], data)
            width, height = png_size(data)
            results[entry["name"]] = {"md5": md5(data), "frames": entry["frames"], "window": entry["window"],
                                      "size": [width, height]}
            print("recorded  %-24s %s  %dx%d  (%.1f s, twice, byte for byte equal)"
                  % (entry["name"], results[entry["name"]]["md5"], width, height, first.seconds))
        sig = signature(device)
        path = baseline_path(sig, args.baseline_dir)
        merged = {}
        if args.only and os.path.isfile(path):
            # A partial recording replaces only what it recorded: the rest stays as it was.
            merged = read_baseline(path).get("fixtures", {})
        merged.update(results)
        catalogue_order = [e["name"] for e in load_catalogue(args.catalogue)]
        ordered = {name: merged[name] for name in catalogue_order if name in merged}
        document = {"format": 1, "signature": sig,
                    "device": {"selected": device["selected"], "vulkan": device["vulkan"],
                               "driver": device["driver"], "offered": device["offered"]},
                    "engineCommit": engine_commit(), "build": build_description(exe),
                    "validation": validated, "fixtures": ordered}
        os.makedirs(args.baseline_dir, exist_ok=True)
        text = json.dumps(document, indent=2)
        text = re.sub(r"\[\s+(\d+),\s+(\d+)\s+\]", r"[\1, \2]", text)      # a size on one line
        with open(path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text + "\n")
        print("\nwrote %s\n  device: %s\n  commit: %s, build %s, validation %s"
              % (os.path.relpath(path, ROOT), sig, document["engineCommit"], document["build"],
                 "active in every run" if validated else "NOT proven (the layers were not loaded)"))
        return 0
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


# --------------------------------------------------------------------------------------------
# check
# --------------------------------------------------------------------------------------------

def cmd_check(args):
    exe = find_engine(args.exe)
    catalogue = load_catalogue(args.catalogue)
    entries = select(catalogue, args.only)
    workdir = tempfile.mkdtemp(prefix="supersonic-fixtures-")
    try:
        rendered = {}
        device = None
        for entry in entries:
            first, second = render_pair(exe, entry, workdir, args.require_validation)
            this_device = parse_device(first.log)
            if device is None:
                device = this_device
            elif signature(this_device) != signature(device):
                raise ToolError("%s drew on %s, the others on %s" % (entry["name"], signature(this_device),
                                                                     signature(device)))
            data = first.png_bytes()
            keep_png(args.png_dir, entry["name"], data)
            rendered[entry["name"]] = (md5(data), png_size(data), first.seconds)
            print("repeatable  %-24s %s  %dx%d  (%.1f s a run)"
                  % (entry["name"], rendered[entry["name"]][0], rendered[entry["name"]][1][0],
                     rendered[entry["name"]][1][1], first.seconds))
        sig = signature(device)
        path = baseline_path(sig, args.baseline_dir)
        every = ("every picture was rendered twice and was byte for byte equal with equal counts%s"
                 % ("; the validation layers were active in every run" if args.require_validation else
                    " (validation layers NOT required: this proves nothing about them)"))
        if not os.path.isfile(path):
            print("\nfixtures: NOT CHECKED against a baseline - there is none for this device:\n  %s\n"
                  "  (looked for %s)\n  %s.\n  Record one deliberately with:  python3 tools/fixtures.py record%s"
                  % (sig, os.path.relpath(path, ROOT), every,
                     " --require-validation" if args.require_validation else ""))
            return EXIT_NOT_CHECKED
        baseline = read_baseline(path)
        recorded = baseline.get("fixtures", {})
        wrong = []
        for entry in entries:
            name = entry["name"]
            have = recorded.get(name)
            md5_now, size_now, _ = rendered[name]
            if have is None:
                wrong.append("%s: the baseline has no entry for it (a fixture added without recording?)" % name)
                continue
            if have.get("frames") != entry["frames"] or have.get("window") != entry["window"]:
                wrong.append("%s: recorded at %s frames in a %s window, the catalogue says %d frames in %s: "
                             "record again" % (name, have.get("frames"), have.get("window"), entry["frames"],
                                               entry["window"]))
                continue
            if have["md5"] != md5_now:
                note = ""
                if have.get("size") and list(have["size"]) != list(size_now):
                    note = (" The picture's SIZE changed (%s recorded, %dx%d now): the editor's panel layout "
                            "moved, which moves every fixture at once and is not a render difference."
                            % ("x".join(str(v) for v in have["size"]), size_now[0], size_now[1]))
                wrong.append("%s: md5 %s, recorded %s.%s" % (name, md5_now, have["md5"], note))
        if not args.only:
            for name in recorded:
                if name not in {e["name"] for e in catalogue}:
                    wrong.append("%s: the baseline names it and the catalogue no longer does" % name)
        if wrong:
            print("\nfixtures: FAILED against %s" % os.path.relpath(path, ROOT))
            for line in wrong:
                print("  " + line)
            print("\nA moved md5 is a finding, never a number to re-record. If the change meant to move the "
                  "picture, show it first (python3 tools/fixtures.py diff) and say so in the commit.")
            return 1
        print("\nfixtures: %d picture(s) match the baseline for %s\n  %s." % (len(entries), sig, every))
        return 0
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


# --------------------------------------------------------------------------------------------
# diff
# --------------------------------------------------------------------------------------------

def parse_region(text):
    if not text:
        return None
    parts = text.split(",")
    if len(parts) != 4 or not all(re.fullmatch(r"\d+", p) for p in parts):
        raise ToolError("--region wants X0,Y0,X1,Y1 in whole pixels, got %r" % text)
    x0, y0, x1, y1 = (int(p) for p in parts)
    if x1 < x0 or y1 < y0:
        raise ToolError("--region's second corner is above or left of its first")
    return (x0, y0, x1, y1)


def cmd_diff(args):
    entries = select(load_catalogue(args.catalogue), args.only)
    region = parse_region(args.region)
    by_directory = bool(args.base_dir or args.new_dir)
    if by_directory == bool(args.base or args.new):
        raise ToolError("diff takes --base and --new (two engines) or --base-dir and --new-dir (two "
                        "folders of <name>.png), not both and not neither")
    workdir = tempfile.mkdtemp(prefix="supersonic-fixtures-")
    differing = 0
    try:
        if by_directory:
            if not (args.base_dir and args.new_dir):
                raise ToolError("--base-dir and --new-dir go together")
            sides = None
        else:
            if not (args.base and args.new):
                raise ToolError("--base and --new go together")
            sides = (find_engine(args.base), find_engine(args.new))
        for entry in entries:
            name = entry["name"]
            if by_directory:
                paths = [os.path.join(args.base_dir, name + ".png"), os.path.join(args.new_dir, name + ".png")]
                missing = [p for p in paths if not os.path.isfile(p)]
                if missing:
                    print("%-24s NOT COMPARED: no %s" % (name, ", ".join(missing)))
                    differing += 1
                    continue
                pictures = []
                for p in paths:
                    with open(p, "rb") as handle:
                        pictures.append(handle.read())
            else:
                pictures = []
                for label, exe, extra in (("base", sides[0], list(args.arg) + list(args.base_arg)),
                                          ("new", sides[1], list(args.arg) + list(args.new_arg))):
                    run = run_engine(exe, entry, os.path.join(workdir, "%s.%s.png" % (name, label)), extra)
                    require_ran(run)
                    pictures.append(run.png_bytes())
            result = diff_pictures(pictures[0], pictures[1], region)
            if not result.identical:
                differing += 1
            print("%-24s %s" % (name, result.describe()))
        total = len(entries)
        print("\n%d of %d fixtures identical%s" % (total - differing, total,
                                                   "" if not differing else ", %d differ" % differing))
        if args.report_only:
            return 0
        return 0 if differing == 0 else 1
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


# --------------------------------------------------------------------------------------------
# list
# --------------------------------------------------------------------------------------------

def cmd_list(args):
    for entry in load_catalogue(args.catalogue):
        kind = "reference" if entry["reference"] else "fixture  "
        print("%s %-24s %3d frames  %-9s  covers: %s" % (kind, entry["name"], entry["frames"], entry["window"],
                                                         ", ".join(entry["covers"]) or "(nothing: the control)"))
        if entry.get("shows"):
            print("          shows: %s" % entry["shows"])
    return 0


# --------------------------------------------------------------------------------------------
# selftest: a gate that cannot fail is the failure this repository has shipped before
# --------------------------------------------------------------------------------------------

def _apply_edit(document, edit):
    """One feature-off edit of fixtures.json, applied to a parsed scene: where it names no key, an error."""
    if "entity" in edit:
        matches = [e for e in document["Entities"] if e.get("Tag") == edit["entity"]]
        if len(matches) != 1:
            raise ToolError("the edit %r names %d entities tagged %r, expected exactly one"
                            % (edit, len(matches), edit["entity"]))
        node = matches[0]
    else:
        node = document
    if "remove" in edit:
        path = edit["remove"].split(".")
        parent = node
        for step in path[:-1]:
            parent = parent[step]
        if path[-1] not in parent:
            raise ToolError("the edit %r removes %r, which the scene does not have" % (edit, edit["remove"]))
        del parent[path[-1]]
        return
    path = edit["set"].split(".")
    parent = node
    for step in path[:-1]:
        if step not in parent:
            raise ToolError("the edit %r sets %r, which the scene does not have" % (edit, edit["set"]))
        parent = parent[step]
    if path[-1] not in parent:
        raise ToolError("the edit %r sets %r, which the scene does not have (a typo would test nothing)"
                        % (edit, edit["set"]))
    parent[path[-1]] = edit["to"]


def flipped_scene(entry, index, directory):
    """A copy of the entry's scene with flip number `index` applied, written under `directory`.

    A flip is a list of edits that take the covered feature out of the scene (or turn it round: a sun that
    does not cast is flipped by making it cast). The picture it renders must differ from the fixture's own.
    """
    with open(os.path.join(ROOT, entry["scene"]), "r", encoding="utf-8") as handle:
        document = json.load(handle)
    for edit in entry["flips"][index]:
        _apply_edit(document, edit)
    path = os.path.join(directory, "%s.flip%d.scene" % (entry["name"], index))
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(document, handle)
    return path


def describe_flip(edits):
    return "; ".join(("%s: " % e["entity"] if "entity" in e else "") +
                     (("set %s = %s" % (e["set"], json.dumps(e["to"]))) if "set" in e else "remove " + e["remove"])
                     for e in edits)


class Selftest:
    def __init__(self):
        self.failures = 0
        self.checks = 0

    def check(self, condition, what):
        self.checks += 1
        if condition:
            print("  ok    " + what)
        else:
            self.failures += 1
            print("  FAIL  " + what)

    def raises(self, function, expect, what):
        """`function` must raise a ToolError whose message holds `expect`."""
        self.checks += 1
        try:
            function()
        except ToolError as error:
            if expect in str(error):
                print("  ok    " + what)
                return
            self.failures += 1
            print("  FAIL  %s: it failed, but saying %r and not %r" % (what, str(error)[:160], expect))
            return
        self.failures += 1
        print("  FAIL  %s: it did not fail" % what)


def _synthetic_picture(width, height, seed):
    """Deterministic pixels with structure in them, so every PNG filter does real work."""
    rows = []
    state = seed
    for y in range(height):
        row = bytearray(width * 4)
        for x in range(width):
            state = (state * 1103515245 + 12345) & 0x7FFFFFFF
            for c in range(3):
                row[4 * x + c] = ((x * 5 + y * 3 + c * 40) + (state >> (16 + c)) % 7) & 255
            row[4 * x + 3] = 255
        rows.append(row)
    return rows


def selftest_pure(t):
    print("The decoder, the diff and the verdict functions, with no engine:")
    width, height = 23, 11
    rows = _synthetic_picture(width, height, 7)
    for name, filters in (("none", [0]), ("sub", [1]), ("up", [2]), ("average", [3]), ("paeth", [4]),
                          ("all five in turn", [0, 1, 2, 3, 4])):
        w, h, decoded = decode_png(encode_png(width, height, rows, filters))
        t.check((w, h) == (width, height) and [bytes(r) for r in decoded] == [bytes(r) for r in rows],
                "a PNG written with the %s filter decodes to the pixels that went in" % name)
    # The Paeth predictor against answers worked out by hand from the PNG specification (a left, b above, c upper
    # left: p = a + b - c, and the nearest of a, b, c to p, ties going a, then b), not against this file's own
    # encoder, which shares the function with the decoder and so cannot catch it being wrong.
    t.check([_paeth(10, 20, 15), _paeth(0, 0, 0), _paeth(100, 50, 20), _paeth(1, 2, 3), _paeth(40, 40, 10)] ==
            [15, 0, 100, 1, 40],
            "the Paeth predictor gives the values the PNG specification gives for five hand-worked cases")
    a = encode_png(width, height, rows, [4])
    t.check(diff_pictures(a, a).identical, "a picture against itself reports identical")
    t.check(diff_pictures(a, encode_png(width, height, rows, [0])).identical,
            "the same pixels in two different files (other filters, other bytes) report identical: "
            "the comparison is of pixels, not of file bytes")

    changed = [bytearray(r) for r in rows]
    changed[6][4 * 9 + 2] = (changed[6][4 * 9 + 2] + 5) & 255
    d = diff_pictures(a, encode_png(width, height, changed))
    t.check(d.pixels == 1 and d.bbox == (9, 6, 9, 6) and d.max_delta == 5,
            "one changed byte is exactly one pixel, at (9,6), by 5 (got %d pixels, %s, delta %d)"
            % (d.pixels, d.bbox, d.max_delta))
    changed[2][4 * 20] ^= 0x40
    d = diff_pictures(a, encode_png(width, height, changed), (5, 5, 12, 8))
    t.check(d.pixels == 2 and d.bbox == (9, 2, 20, 6) and d.inside == 1 and d.outside == 1,
            "two changed pixels give their bounding box, and one is inside the region and one outside "
            "(got %d, %s, inside %s, outside %s)" % (d.pixels, d.bbox, d.inside, d.outside))
    other = encode_png(width + 1, height, _synthetic_picture(width + 1, height, 7))
    d = diff_pictures(a, other)
    t.check(d.size_differs and not d.identical, "pictures of different sizes are a difference, not an error")

    # Repeatability and the validation requirement, fed what they must refuse.
    workdir = tempfile.mkdtemp(prefix="supersonic-fixtures-selftest-")
    try:
        entry = {"name": "control"}
        p1, p2 = os.path.join(workdir, "1.png"), os.path.join(workdir, "2.png")
        with open(p1, "wb") as handle:
            handle.write(a)
        with open(p2, "wb") as handle:
            handle.write(encode_png(width, height, changed))
        counts = "[Counts] Per frame:\n  Draw calls: 3 (worst 3)\n"
        same = Run(entry, 0, counts, p1, 0.0)
        t.check(not _raises(lambda: require_repeatable(same, Run(entry, 0, counts, p1, 0.0))),
                "two equal pictures with equal counts are accepted (the positive control)")
        t.raises(lambda: require_repeatable(same, Run(entry, 0, counts, p2, 0.0)), "different pictures",
                 "two different pictures are refused as not repeatable")
        t.raises(lambda: require_repeatable(same, Run(entry, 0, counts.replace("3", "4"), p1, 0.0)),
                 "different counts", "two runs that drew different counts are refused")
        t.raises(lambda: require_repeatable(Run(entry, 0, "no block\n", p1, 0.0), Run(entry, 0, "no block\n", p1, 0.0)),
                 "no [Counts] block", "a log with no [Counts] block is refused, not compared empty")
        t.check(not _raises(lambda: require_validation_line(Run(entry, 0, "x\n" + CLEAN_LINE + "\n", p1, 0.0))),
                "a log with the clean-exit line passes --require-validation (the positive control)")
        t.raises(lambda: require_validation_line(Run(entry, 0, "[Counts] ...\nall fine\n", p1, 0.0)),
                 "validation layers were not loaded", "a log WITHOUT the clean-exit line fails --require-validation")
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

    t.check(signature_key("llvmpipe (LLVM 20.1.2, 256 bits) | Vulkan 1.4.318 | driver 104865800") ==
            "llvmpipe-llvm-20-1-2-256-bits-vulkan-1-4-318-driver-104865800",
            "a device signature becomes a file name")
    log = ("[VulkanDevice] GPU offered: a, Vulkan 1.0.0\n[VulkanDevice] GPU offered: b, Vulkan 1.0.0\n"
           "[VulkanDevice] Selected Physical GPU: b (Type: Discrete GPU)\n"
           "[VulkanDevice] The GPU reports Vulkan 1.3.7 (driver 99); the allocator is told 1.2.\n")
    device = parse_device(log)
    t.check(signature(device) == "b | Vulkan 1.3.7 | driver 99" and device["offered"] == ["a, Vulkan 1.0.0", "b, Vulkan 1.0.0"],
            "the signature is the SELECTED GPU's, and the GPUs offered are kept only for information")
    t.raises(lambda: parse_device("nothing here"), "does not name the selected GPU", "a log with no GPU lines is refused")


def _raises(function):
    try:
        function()
    except ToolError:
        return True
    return False


def selftest_engine(t, exe, require_validation):
    print("\nThe engine, %s:" % exe)
    entries = load_catalogue(CATALOGUE)
    workdir = tempfile.mkdtemp(prefix="supersonic-fixtures-selftest-")
    try:
        subject = next(e for e in entries if not e["reference"])

        # A real picture, one byte changed in a copy: the diff must find exactly that pixel.
        run = run_engine(exe, subject, os.path.join(workdir, "subject.png"))
        require_ran(run)
        original = run.png_bytes()
        width, height, rows = decode_png(original)
        at = (width // 3, height // 2)
        changed = [bytearray(r) for r in rows]
        changed[at[1]][4 * at[0] + 1] ^= 0x01
        d = diff_pictures(original, encode_png(width, height, changed))
        t.check(d.pixels == 1 and d.bbox == (at[0], at[1], at[0], at[1]) and d.max_delta == 1,
                "%s: one byte flipped in a copy of its picture is exactly one differing pixel, at %s"
                % (subject["name"], at))
        t.check(diff_pictures(original, encode_png(width, height, rows)).identical,
                "%s: its picture re-encoded by this tool still reports identical to itself" % subject["name"])

        # The same fixture in a deliberately different window.
        other = dict(subject, window="1180x700")
        run2 = run_engine(exe, other, os.path.join(workdir, "other.png"))
        require_ran(run2)
        d = diff_pictures(original, run2.png_bytes())
        t.check(not d.identical, "%s: rendered in a deliberately different window (1180x700) it differs: %s"
                % (subject["name"], d.describe()))

        # Every fixture's feature flipped must change its picture: a fixture that does not is a gate that
        # passes while the feature is broken. Each flip is its own render.
        flipped = 0
        for entry in entries:
            if not entry["flips"]:
                continue
            normal = run_engine(exe, entry, os.path.join(workdir, entry["name"] + ".on.png"))
            require_ran(normal)
            for index, edits in enumerate(entry["flips"]):
                path = flipped_scene(entry, index, workdir)
                changed = run_engine(exe, entry, os.path.join(workdir, "%s.flip%d.png" % (entry["name"], index)),
                                     scene=path)
                require_ran(changed)
                d = diff_pictures(normal.png_bytes(), changed.png_bytes())
                flipped += 1
                t.check(not d.identical and not d.size_differs,
                        "%s: with %s the picture changes: %s" % (entry["name"], describe_flip(edits), d.describe()))
        t.check(flipped > 0, "at least one fixture declares a flip")

        # The verdicts of check and record, end to end, in a baseline folder of their own.
        scratch = os.path.join(workdir, "baseline")
        script = os.path.abspath(__file__)

        def tool(*arguments):
            # Without the status file of the relaunch this selftest may be running in: a nested tool would write its own
            # exit code into it, and only the outermost run's last word is the answer.
            nested = {k: v for k, v in os.environ.items() if k != "SUPERSONIC_FIXTURES_STATUS"}
            done = subprocess.run([sys.executable, script] + list(arguments), cwd=ROOT, env=nested,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=RUN_TIMEOUT_SECONDS)
            return done.returncode, done.stdout.decode("utf-8", errors="replace")

        common = ["--exe", exe, "--only", subject["name"], "--baseline-dir", scratch]
        code, out = tool("check", *common)
        t.check(code == EXIT_NOT_CHECKED and "NOT CHECKED" in out,
                "check with no baseline for the device exits %d and says NOT CHECKED (got %d)" % (EXIT_NOT_CHECKED, code))
        code, out = tool("record", *common)
        t.check(code == 0, "record writes a baseline for the device (exit %d)" % code)
        code, out = tool("check", *common)
        t.check(code == 0 and "match the baseline" in out,
                "check against the baseline just recorded passes (the positive control; exit %d)" % code)
        files = [f for f in os.listdir(scratch) if f.endswith(".json")] if os.path.isdir(scratch) else []
        if len(files) == 1:
            path = os.path.join(scratch, files[0])
            document = read_baseline(path)
            digest = document["fixtures"][subject["name"]]["md5"]
            document["fixtures"][subject["name"]]["md5"] = ("0" if digest[0] != "0" else "1") + digest[1:]
            with open(path, "w", encoding="utf-8") as handle:
                json.dump(document, handle)
            code, out = tool("check", *common)
            t.check(code == 1 and subject["name"] in out and "md5" in out,
                    "a baseline with one md5 altered makes check fail, naming %s (exit %d)" % (subject["name"], code))
            # The same failing verdict, from a process with no DISPLAY, which relaunches itself under xvfb-run, with an
            # xvfb-run that always exits 5 as the real one does when its cleanup races the X server: the tool's own
            # answer, not xvfb-run's, must come back.
            real = shutil.which("xvfb-run")
            if sys.platform.startswith("linux") and real:
                fake_dir = os.path.join(workdir, "fake-xvfb")
                os.makedirs(fake_dir)
                with open(os.path.join(fake_dir, "xvfb-run"), "w", encoding="utf-8") as fake:
                    fake.write("#!/bin/sh\n%s \"$@\"\nexit 5\n" % real)
                os.chmod(os.path.join(fake_dir, "xvfb-run"), 0o755)
                bare = {k: v for k, v in os.environ.items()
                        if k not in ("DISPLAY", "WAYLAND_DISPLAY", "SUPERSONIC_FIXTURES_XVFB", "SUPERSONIC_FIXTURES_STATUS")}
                bare["PATH"] = fake_dir + os.pathsep + os.environ.get("PATH", "")
                done = subprocess.run([sys.executable, script, "check"] + common, cwd=ROOT, env=bare,
                                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=RUN_TIMEOUT_SECONDS)
                text = done.stdout.decode("utf-8", errors="replace")
                t.check(done.returncode == 1 and subject["name"] in text and "xvfb-run exited 5" in text,
                        "the same failing check relaunched under an xvfb-run that exits 5 still exits 1 and names %s "
                        "(exit %d)" % (subject["name"], done.returncode))
        else:
            t.check(False, "record wrote exactly one baseline file (found %d)" % len(files))

        # --require-validation against an engine whose log lacks the line: a wrapper that runs the real
        # engine and takes the line out of what it prints. POSIX only (it is a script with a shebang).
        if os.name == "posix":
            wrapper = os.path.join(workdir, "engine-without-the-line")
            with open(wrapper, "w", encoding="utf-8") as handle:
                handle.write("#!%s\nimport subprocess, sys\n"
                             "done = subprocess.run([%r] + sys.argv[1:], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)\n"
                             "sys.stdout.write(done.stdout.decode('utf-8', 'replace').replace(%r, ''))\n"
                             "sys.exit(done.returncode)\n" % (sys.executable, exe, CLEAN_LINE))
            os.chmod(wrapper, 0o755)
            code, out = tool("check", "--exe", wrapper, "--only", subject["name"], "--baseline-dir", scratch,
                             "--require-validation")
            t.check(code == 1 and "validation layers were not loaded" in out,
                    "check --require-validation against an engine whose log lacks the clean-exit line fails (exit %d)" % code)
        if require_validation:
            run3 = run_engine(exe, subject, os.path.join(workdir, "v.png"))
            require_ran(run3)
            t.check(CLEAN_LINE in run3.log, "this engine really printed the clean-exit line (the layers loaded)")
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


def cmd_selftest(args):
    t = Selftest()
    selftest_pure(t)
    if not args.no_engine:
        selftest_engine(t, find_engine(args.exe), args.require_validation)
    print("\nselftest: %d checks, %d failed" % (t.checks, t.failures))
    return 1 if t.failures else 0


# --------------------------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(description="Fixture pictures: record, check and diff (see the file header).")
    parser.add_argument("--catalogue", default=CATALOGUE, help=argparse.SUPPRESS)
    sub = parser.add_subparsers(dest="command", required=True)

    def engine_options(p, baseline=True):
        p.add_argument("--exe", help="the engine binary (default: build/SupersonicEngine and its neighbours)")
        p.add_argument("--only", help="comma-separated fixture names, instead of every entry")
        p.add_argument("--png-dir", help="keep each rendered picture here as <name>.png (for the eyes, and "
                                         "for diffing two machines' folders)")
        p.add_argument("--require-validation", action="store_true",
                       help="fail unless every engine run printed '%s'" % CLEAN_LINE)
        if baseline:
            p.add_argument("--baseline-dir", default=BASELINE_DIR, help=argparse.SUPPRESS)

    sub.add_parser("list", help="the catalogue").set_defaults(function=cmd_list)

    record = sub.add_parser("record", help="render every entry twice and write the baseline for this device")
    engine_options(record)
    record.set_defaults(function=cmd_record)

    check = sub.add_parser("check", help="render every entry twice and compare with this device's baseline")
    engine_options(check)
    check.set_defaults(function=cmd_check)

    diff = sub.add_parser("diff", help="where two builds, or two folders of pictures, differ")
    diff.add_argument("--base", help="the old engine binary")
    diff.add_argument("--new", help="the new engine binary")
    diff.add_argument("--arg", action="append", default=[], help="an engine argument for both runs (repeatable; write --arg=--compact-scene, with the equals sign, for one that starts with --)")
    diff.add_argument("--base-arg", action="append", default=[], help="an engine argument for the old build only")
    diff.add_argument("--new-arg", action="append", default=[], help="an engine argument for the new build only")
    diff.add_argument("--base-dir", help="a folder of <name>.png, instead of an engine")
    diff.add_argument("--new-dir", help="a folder of <name>.png, instead of an engine")
    diff.add_argument("--only", help="comma-separated fixture names")
    diff.add_argument("--region", help="X0,Y0,X1,Y1: count differing pixels inside and outside this box")
    diff.add_argument("--report-only", action="store_true", help="exit 0 whatever the result (default: 1 if any differ)")
    diff.set_defaults(function=cmd_diff)

    selftest = sub.add_parser("selftest", help="prove the tool can see a difference and can fail")
    selftest.add_argument("--exe", help="the engine binary")
    selftest.add_argument("--no-engine", action="store_true", help="only the parts that need no engine")
    selftest.add_argument("--require-validation", action="store_true",
                          help="also require that this engine's log holds the clean-exit line")
    selftest.set_defaults(function=cmd_selftest)

    args = parser.parse_args(argv)
    try:
        if args.command in ("record", "check") or (args.command == "selftest" and not args.no_engine) or (
                args.command == "diff" and (args.base or args.new)):
            relaunched = relaunch_under_xvfb()
            if relaunched is not None:
                return relaunched
        return say_status(args.function(args))
    except ToolError as error:
        print("fixtures: %s" % error, file=sys.stderr)
        return say_status(1)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""A transcription of the arithmetic of src/core/Spline.cpp in Python, and the source of the golden tables
tests/test_spline.cpp pins.

WHY IT EXISTS. A path follower is in the state hash and a replay walks the same curve, so the numbers are part of what
a run reproduces. The table in the test is therefore not recorded from the C++ (that would only say "this build agrees
with itself"): it is produced here, by the same operations written again in another language. Python floats are IEEE
doubles evaluated one operation at a time with no contraction; for + - * / and sqrt, computing in binary64 and rounding
to binary32 gives the correctly rounded binary32 result, so float32 arithmetic is f32() after each operation.

WHAT IT CHECKS OF ITSELF. The arc length of a curve with a known one (the parabola y = x^2 on [0, 1], written as a
cubic) must be within 5e-4 of it and below it, and a polyline of 3 and 4 units must measure 7 exactly.

USE.
    python3 tools/spline_ref.py                    print the golden block
    python3 tools/spline_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is generated
                                                   now (tools/check.sh docs runs this)
    python3 tools/spline_ref.py --write FILE...    rewrite the blocks inside FILE in place

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one by
hand: a row that disagrees with the C++ is a finding about the C++ or about this file, and the table is regenerated
from here, never from the code under test.
"""

import bisect
import math
import struct
import sys


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bits32(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


SUBDIVISIONS = 32


# ---- vectors in float32, component by component, in the order Spline.cpp writes them --------------------------------

def add(a, b):
    return tuple(f32(a[i] + b[i]) for i in range(3))


def sub(a, b):
    return tuple(f32(a[i] - b[i]) for i in range(3))


def scale(a, k):
    return tuple(f32(a[i] * k) for i in range(3))


def divide(a, k):
    return tuple(f32(a[i] / k) for i in range(3))


def lerp(a, b, u):
    keep = f32(1.0 - u)
    return tuple(f32(f32(keep * a[i]) + f32(u * b[i])) for i in range(3))


# ---- segments ----------------------------------------------------------------------------------------------------

def segments(kind, closed, points):
    """A list of (b0, b1, b2, b3) in float32; a polyline segment uses b0 and b3 only."""
    n = len(points)
    out = []
    if kind == "polyline":
        count = n if closed else n - 1
        if n < 2:
            return []
        for i in range(count):
            a, b = points[i], points[(i + 1) % n]
            out.append((a, a, b, b))
    elif kind == "catmullrom":
        if n < 2:
            return []
        count = n if closed else n - 1

        def at(i):
            if closed:
                return points[i % n]
            if i < 0:
                return sub(scale(points[0], 2.0), points[1])
            if i >= n:
                return sub(scale(points[n - 1], 2.0), points[n - 2])
            return points[i]

        for i in range(count):
            p0, p1, p2, p3 = at(i - 1), at(i), at(i + 1), at(i + 2)
            out.append((p1, add(p1, divide(sub(p2, p0), 6.0)), sub(p2, divide(sub(p3, p1), 6.0)), p2))
    elif kind == "bezier":
        count = n // 3 if closed else (n - 1) // 3 if n >= 1 else 0
        for i in range(count):
            end = 3 * i + 3
            if closed:
                end %= 3 * count
            out.append((points[3 * i], points[3 * i + 1], points[3 * i + 2], points[end]))
    elif kind == "hermite":
        knots = n // 2
        if knots < 2:
            return []
        count = knots if closed else knots - 1
        for i in range(count):
            j = (i + 1) % knots
            p0, t0, p1, t1 = points[2 * i], points[2 * i + 1], points[2 * j], points[2 * j + 1]
            out.append((p0, add(p0, divide(t0, 3.0)), sub(p1, divide(t1, 3.0)), p1))
    else:
        raise ValueError(kind)
    return out


class Path:
    def __init__(self, kind, closed, points):
        points = [tuple(f32(c) for c in p) for p in points]
        self.straight = kind == "polyline"
        self.chords = 1 if self.straight else SUBDIVISIONS
        self.segments = segments(kind, closed, points)
        if not self.segments:
            self.samples = [points[0]] if points else []
            self.lengths = [0.0] if points else []
            return
        self.samples = [self.evaluate(0, 0.0)]
        self.lengths = [0.0]
        total = 0.0
        for s in range(len(self.segments)):
            for j in range(1, self.chords + 1):
                point = self.evaluate(s, f32(f32(float(j)) / f32(float(self.chords))))
                last = self.samples[-1]
                d = [float(point[i]) - float(last[i]) for i in range(3)]
                total += math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
                self.samples.append(point)
                self.lengths.append(total)

    def evaluate(self, segment, u):
        b0, b1, b2, b3 = self.segments[segment]
        if self.straight:
            return lerp(b0, b3, u)
        q0, q1, q2 = lerp(b0, b1, u), lerp(b1, b2, u), lerp(b2, b3, u)
        return lerp(lerp(q0, q1, u), lerp(q1, q2, u), u)

    def derivative(self, segment, u):
        b0, b1, b2, b3 = self.segments[segment]
        if self.straight:
            return sub(b3, b0)
        d0, d1, d2 = sub(b1, b0), sub(b2, b1), sub(b3, b2)
        return scale(lerp(lerp(d0, d1, u), lerp(d1, d2, u), u), 3.0)

    def length(self):
        return f32(self.lengths[-1]) if self.lengths else 0.0

    def locate(self, s):
        total = self.lengths[-1]
        if not total > 0.0:
            return None
        if not s > 0.0:
            return bisect.bisect_right(self.lengths, 0.0), 0.0
        if s >= total:
            return bisect.bisect_left(self.lengths, total), 1.0
        end = bisect.bisect_right(self.lengths, s)
        return end, f32((s - self.lengths[end - 1]) / (self.lengths[end] - self.lengths[end - 1]))

    def parameter(self, end, fraction):
        segment = (end - 1) // self.chords
        j = (end - 1) % self.chords
        return segment, f32(f32(float(j) + fraction) / float(self.chords))

    def sample_by_distance(self, s):
        if not self.samples:
            return (0.0, 0.0, 0.0)
        if not s > 0.0 or not self.segments:
            return self.samples[0]
        if s >= self.length() or s >= self.lengths[-1]:
            return self.samples[-1]
        found = self.locate(s)
        if found is None:
            return self.samples[0]
        return self.evaluate(*self.parameter(*found))

    def tangent_by_distance(self, s):
        found = self.locate(s) if self.samples else None
        if found is None:
            return (0.0, 0.0, 0.0)
        end, fraction = found
        for vector in (self.derivative(*self.parameter(end, fraction)),
                       tuple(float(self.samples[end][i]) - float(self.samples[end - 1][i]) for i in range(3))):
            d = [float(v) for v in vector]
            length = math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
            if length > 0.0:
                return tuple(f32(d[i] / length) for i in range(3))
        return (0.0, 0.0, 0.0)


# ---- the splines the test pins -------------------------------------------------------------------------------------

# Every coordinate is exactly representable, so this file and the C++ start from the same bits.
CASES = [
    ("polyline", False, [(0, 0, 0), (3, 0, 0), (3, 4, 0), (3, 4, 0), (-1, 4, 2)]),
    ("catmullrom", False, [(0, 0, 0), (4, 1, 0), (5, 5, 2), (1, 6, -1), (-3, 2, 0)]),
    ("catmullrom", True, [(0, 0, 0), (6, 0, 1), (6, 0, 6), (0, 0, 6)]),
    ("bezier", False, [(0, 0, 0), (1, 2, 0), (3, 2, 0), (4, 0, 0), (5, -2, 1), (7, -2, 1), (8, 0, 0)]),
    ("hermite", False, [(0, 0, 0), (6, 0, 0), (4, 4, 0), (0, 6, 0), (0, 4, 4), (-6, 0, 0)]),
]
KINDS = {"polyline": "Polyline", "catmullrom": "CatmullRom", "bezier": "Bezier", "hermite": "Hermite"}
STEPS = 8


def check_itself():
    parabola = Path("bezier", False, [(0, 0, 0), (1.0 / 3.0, 0, 0), (2.0 / 3.0, 1.0 / 3.0, 0), (1, 1, 0)])
    exact = math.sqrt(5.0) / 2.0 + math.asinh(2.0) / 4.0
    assert 0.0 <= exact - parabola.lengths[-1] < 5e-4, "the parabola's length"
    assert Path("polyline", False, [(0, 0, 0), (3, 0, 0), (3, 4, 0)]).length() == 7.0, "3 + 4"
    square = Path("catmullrom", True, [(0, 0, 0), (6, 0, 1), (6, 0, 6), (0, 0, 6)])
    assert square.samples[0] == square.samples[-1], "a closed path ends where it began"


def vec(v):
    return "{" + ", ".join("0x%08xu" % bits32(c) for c in v) + "}"


def block():
    check_itself()
    lines = ["// BEGIN GOLDEN spline (tools/spline_ref.py)"]
    lines.append("// {type, closed, point count, points (x, y, z as they are written in the source), length bits, rows of {s, point, tangent} bits}")
    for index, (kind, closed, points) in enumerate(CASES):
        path = Path(kind, closed, points)
        lines.append("static const SplineGolden kSpline%d{" % index)
        lines.append("    SplineType::%s, %s, {%s}," % (KINDS[kind], "true" if closed else "false",
                     ", ".join("{%s}" % ", ".join("%.1ff" % c for c in p) for p in points)))
        lines.append("    0x%08xu," % bits32(path.length()))
        lines.append("    {")
        for k in range(STEPS + 1):
            s = f32(path.length() * f32(k / STEPS))
            lines.append("        {0x%08xu, %s, %s}," % (bits32(s), vec(path.sample_by_distance(s)), vec(path.tangent_by_distance(s))))
        lines.append("    }};")
    lines.append("static const SplineGolden* const kSplineGoldens[] = {%s};" % ", ".join("&kSpline%d" % i for i in range(len(CASES))))
    lines.append("// END GOLDEN spline")
    return "\n".join(lines)


# ---- the follower's step -----------------------------------------------------------------------------------------

def advance(mode, distance, backwards, speed, dt, length, closed):
    """PathFollowerSystem::Advance: (distance, backwards, finished, jumped)."""
    if not length > 0.0:
        return 0.0, False, mode == "once", False
    at = distance
    step = f32(speed * dt)
    if at < 0.0:
        at = 0.0
    cut = at > f32(length + max(f32(1.0e-3), f32(length * f32(1.0e-4))))
    if mode == "once":
        at = min(at, length)
        d = f32(at + step)
        d = 0.0 if d < 0.0 else length if d > length else d
        return d, False, (speed > 0.0 and d >= length) or (speed < 0.0 and d <= 0.0), cut
    if mode == "loop":
        past = at >= length
        if past:
            at = math.fmod(at, length)
        raw = f32(at + step)
        d = math.fmod(raw, length)
        if d < 0.0:
            d = f32(d + length)
        if not d < length:
            d = 0.0
        return d, False, False, cut or ((not closed) and (past or raw >= length or raw < 0.0))
    at = min(at, length)
    total = f32(length * 2.0)
    phase = math.fmod(f32((f32(total - at) if backwards else at) + step), total)
    if phase < 0.0:
        phase = f32(phase + total)
    if not phase < total:
        phase = 0.0
    back = phase > length
    return (f32(total - phase) if back else phase), back, False, cut


# mode, start distance, start backwards, speed, dt, length, closed path
FOLLOWER_CASES = [
    ("once", 0.0, False, 4.0, 0.25, 10.0, False),
    ("once", 10.0, False, -3.0, 0.5, 10.0, False),
    ("loop", 0.0, False, 7.0, 0.1, 5.0, False),
    ("loop", 4.875, False, -7.0, 0.1, 5.0, True),
    ("loop", 12.5, False, 100.0, 0.3, 5.0, False),
    ("pingpong", 0.0, False, 3.3, 0.1, 5.0, False),
    ("pingpong", 2.0, True, 25.0, 1.0, 10.0, False),
    ("pingpong", 1.0, False, -3.0, 0.7, 4.0, False),
    ("once", 2.0, False, 0.0, 0.5, 8.0, False),
    ("pingpong", 3.0, False, 2.0, 1.0 / 60.0, 3.25, False),
]
MODES = {"once": "Once", "loop": "Loop", "pingpong": "PingPong"}
FOLLOWER_STEPS = 12


def follower_block():
    lines = ["// BEGIN GOLDEN follower (tools/spline_ref.py)"]
    lines.append("// {mode, start distance bits, start backwards, speed bits, dt bits, length bits, closed, {distance bits, flags: 1 backwards, 2 finished, 4 jumped}}")
    lines.append("static const FollowerGolden kFollowerGoldens[] = {")
    for mode, distance, backwards, speed, dt, length, closed in FOLLOWER_CASES:
        distance, speed, dt, length = f32(distance), f32(speed), f32(dt), f32(length)
        rows = []
        d, b = distance, backwards
        for _ in range(FOLLOWER_STEPS):
            d, b, finished, jumped = advance(mode, d, b, speed, dt, length, closed)
            rows.append("{0x%08xu, %du}" % (bits32(d), (1 if b else 0) | (2 if finished else 0) | (4 if jumped else 0)))
        lines.append("    {PathMode::%s, 0x%08xu, %s, 0x%08xu, 0x%08xu, 0x%08xu, %s," % (
            MODES[mode], bits32(distance), "true" if backwards else "false", bits32(speed), bits32(dt), bits32(length), "true" if closed else "false"))
        lines.append("     {%s}}," % ", ".join(rows))
    lines.append("};")
    lines.append("// END GOLDEN follower")
    return "\n".join(lines)


BLOCKS = {"spline": block, "follower": follower_block}


def split(text, name):
    begin = "// BEGIN GOLDEN %s " % name
    end = "// END GOLDEN %s" % name
    a = text.find(begin)
    b = text.find(end, a)
    if a < 0 or b < 0:
        return None
    return a, b + len(end)


def main(argv):
    if len(argv) == 1:
        for make in BLOCKS.values():
            print(make())
        return 0
    mode, files = argv[1], argv[2:]
    if mode not in ("--check", "--write") or not files:
        print(__doc__)
        return 2
    status = 0
    found = 0
    for name in files:
        with open(name, "r", encoding="utf-8", newline="") as handle:
            text = handle.read()
        crlf = "\r\n" in text
        text = text.replace("\r\n", "\n")
        for blockName, make in BLOCKS.items():
            where = split(text, blockName)
            if where is None:
                continue
            found += 1
            wanted = make()
            if text[where[0]:where[1]] == wanted:
                continue
            if mode == "--check":
                print("%s: the block '%s' differs from tools/spline_ref.py" % (name, blockName))
                status = 1
            else:
                text = text[:where[0]] + wanted + text[where[1]:]
        if mode == "--write":
            with open(name, "w", encoding="utf-8", newline="") as handle:
                handle.write(text.replace("\n", "\r\n") if crlf else text)
    if found < len(BLOCKS):
        print("a golden block is missing: found %d of %d" % (found, len(BLOCKS)))
        status = 1
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv))

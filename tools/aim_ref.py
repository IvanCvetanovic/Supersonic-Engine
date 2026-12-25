#!/usr/bin/env python3
"""A transcription of the arithmetic of src/core/PlayerAim.cpp in Python, and the source of the golden tables
tests/test_playeraim.cpp pins.

WHY IT EXISTS. An aim, a recoil and a spread are simulation state: a replay or a lockstep peer must get the same bits, so
they may not depend on a C runtime's last bit. The tables in the test are therefore not recorded from the C++ (that would
only say "this build agrees with itself"): they are produced here, by the same operations written again in another
language. Every float operation is made in double and rounded to float once, which for + - * / and sqrt is the float
operation's own result, and DetMath evaluates in double and rounds once too (tools/easing_ref.py transcribes it and is
loaded from beside this file). The method is the one tools/random_ref.py and tools/easing_ref.py follow.

USE.
    python3 tools/aim_ref.py                    print the golden blocks
    python3 tools/aim_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is generated
                                                now (tools/check.sh docs runs this)
    python3 tools/aim_ref.py --write FILE...    rewrite the blocks inside FILE in place

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one by
hand: a row that disagrees with the C++ is a finding about the C++ or about this file, and the table is regenerated
from here, never from the code under test.
"""

import importlib.util
import math
import os
import sys


def _load_easing_ref():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "easing_ref.py")
    spec = importlib.util.spec_from_file_location("easing_ref", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


E = _load_easing_ref()
f32 = E.f32
bits32 = E.bits32


def fmul(a, b):
    return f32(a * b)


def fadd(a, b):
    return f32(a + b)


def fsub(a, b):
    return f32(a - b)


def fdiv(a, b):
    return f32(a / b)


def fsqrt(a):
    return f32(math.sqrt(a))


PI = f32(math.pi)
TWO_PI = f32(2.0 * math.pi)
INV_E = f32(math.exp(-1.0))


# ---- PlayerAim.cpp ------------------------------------------------------------------------------------------------

def length2(x, y, z):
    return fadd(fadd(fmul(x, x), fmul(y, y)), fmul(z, z))


def normalise(v, fallback):
    l2 = length2(*v)
    if not (l2 > 0.0):
        return fallback
    inv = fdiv(1.0, fsqrt(l2))
    return (fmul(v[0], inv), fmul(v[1], inv), fmul(v[2], inv))


def forward(yaw, pitch):
    sy, cy = E.sincos(f32(yaw))
    sp, cp = E.sincos(f32(pitch))
    return normalise((fmul(cy, cp), sp, fmul(sy, cp)), (0.0, 0.0, -1.0))


def spread_cone(fwd, half_angle, u1, u2):
    half_angle = f32(half_angle)
    if not (half_angle > 0.0):
        return fwd
    half_angle = min(half_angle, PI)
    s = E.det_sin(fmul(half_angle, 0.5))
    k = fmul(u1, fmul(fmul(2.0, s), s))
    cos_t = fsub(1.0, k)
    sin_t = fsqrt(fmul(k, fsub(2.0, k)))
    sp, cp = E.sincos(fmul(TWO_PI, u2))
    fx, fy, fz = fwd
    right = (f32(-fz), 0.0, fx)
    l2 = fadd(fmul(right[0], right[0]), fmul(right[2], right[2]))
    if not (l2 > f32(1e-12)):
        right = (1.0, 0.0, 0.0)
    else:
        inv = fdiv(1.0, fsqrt(l2))
        right = (fmul(right[0], inv), 0.0, fmul(right[2], inv))
    rx, ry, rz = right
    up = (fsub(fmul(ry, fz), fmul(rz, fy)), fsub(fmul(rz, fx), fmul(rx, fz)), fsub(fmul(rx, fy), fmul(ry, fx)))
    out = []
    for i in range(3):
        side = fadd(fmul(right[i], cp), fmul(up[i], sp))
        out.append(fadd(fmul(fwd[i], cos_t), fmul(side, sin_t)))
    return normalise(tuple(out), fwd)


def spring_step(x, v, omega, dt):
    x, v, omega, dt = f32(x), f32(v), f32(omega), f32(dt)
    if not (dt > 0.0):
        return x, v
    if not (omega > 0.0) or math.isinf(omega):
        omega = 0.0
    e = E.det_pow(INV_E, fmul(omega, dt))
    temp = fmul(fadd(v, fmul(omega, x)), dt)
    nv = fmul(fsub(v, fmul(omega, temp)), e)
    nx = fmul(fadd(x, temp), e)
    if not (math.isfinite(nx) and math.isfinite(nv)):
        return 0.0, 0.0
    if abs(nx) < f32(1e-6) and abs(nv) < f32(1e-5):
        return 0.0, 0.0
    return nx, nv


# ---- the golden tables --------------------------------------------------------------------------------------------

DEG = f32(math.pi / 180.0)
FORWARD_SAMPLES = [
    (0.0, 0.0), (-f32(math.pi / 2.0), 0.0), (f32(math.pi / 2.0), 0.0), (PI, 0.0), (-PI, 0.0),
    (0.3, 0.5), (2.5, -1.2), (-2.9, 1.5), (f32(10 * DEG), f32(89 * DEG)), (1.0, -f32(89 * DEG)),
    (f32(100.0), 0.25), (0.001, -0.002),
]
SPREAD_SAMPLES = [
    (0.0, 0.0, 0.05, 0.0, 0.0), (0.0, 0.0, 0.05, 0.99, 0.25), (-f32(math.pi / 2.0), 0.0, 0.3, 0.5, 0.5),
    (0.7, 0.4, 0.1, 0.25, 0.75), (2.0, -1.0, 1.0, 0.75, 0.1), (0.0, f32(89 * DEG), 0.2, 0.6, 0.9),
    (1.3, 0.2, 3.0, 0.9, 0.33),
]
SPRING_RUNS = [(0.1, 0.0, 12.0), (0.0, 2.0, 25.0), (-0.05, -0.3, 4.0)]
SPRING_STEPS = 12


def h32(v):
    return "0x%08Xu" % v


def block(name, lines):
    return ["// BEGIN GOLDEN %s" % name] + lines + ["// END GOLDEN %s" % name]


def row(values):
    return "{" + ", ".join(h32(bits32(v)) for v in values) + "}"


def gen_forward():
    out = ["constexpr size_t kForwardSamples = %d;" % len(FORWARD_SAMPLES),
           "// yaw, pitch, then the forward vector's x, y, z (all as float bits).",
           "constexpr uint32_t kForwardGolden[kForwardSamples][5] = {"]
    for yaw, pitch in FORWARD_SAMPLES:
        y, p = f32(yaw), f32(pitch)
        out.append("    %s," % row((y, p) + forward(y, p)))
    out.append("};")
    return block("aim-forward", out)


def gen_spread():
    out = ["constexpr size_t kSpreadSamples = %d;" % len(SPREAD_SAMPLES),
           "// yaw, pitch, half angle, u1, u2, then the direction's x, y, z (all as float bits).",
           "constexpr uint32_t kSpreadGolden[kSpreadSamples][8] = {"]
    for yaw, pitch, half, u1, u2 in SPREAD_SAMPLES:
        args = (f32(yaw), f32(pitch), f32(half), f32(u1), f32(u2))
        out.append("    %s," % row(args + spread_cone(forward(args[0], args[1]), args[2], args[3], args[4])))
    out.append("};")
    return block("aim-spread", out)


def gen_spring():
    step = f32(1.0 / 60.0)
    out = ["constexpr size_t kSpringRuns = %d;" % len(SPRING_RUNS),
           "constexpr size_t kSpringSteps = %d;" % SPRING_STEPS,
           "// Run r starts at x0, v0 with omega (the first three bits); steps at 1/60 s give x, v pairs.",
           "constexpr uint32_t kSpringStart[kSpringRuns][3] = {"]
    for start in SPRING_RUNS:
        out.append("    %s," % row(tuple(f32(s) for s in start)))
    out.append("};")
    out.append("constexpr uint32_t kSpringGolden[kSpringRuns][kSpringSteps][2] = {")
    for x0, v0, omega in SPRING_RUNS:
        x, v = f32(x0), f32(v0)
        pairs = []
        for _ in range(SPRING_STEPS):
            x, v = spring_step(x, v, omega, step)
            pairs.append(row((x, v)))
        out.append("    {%s}," % ", ".join(pairs))
    out.append("};")
    return block("aim-spring", out)


HOMES = {"aim-forward": "test_playeraim.cpp", "aim-spread": "test_playeraim.cpp", "aim-spring": "test_playeraim.cpp"}
GENERATORS = [gen_forward, gen_spread, gen_spring]


def all_blocks():
    result = {}
    for gen in GENERATORS:
        lines = gen()
        result[lines[0].split()[-1]] = lines
    assert set(result) == set(HOMES), "every generated block needs a home in HOMES: %s" % sorted(set(result) ^ set(HOMES))
    return result


def sanity():
    """Facts the transcription did not produce: libm and the closed form of the spring."""
    for yaw, pitch in FORWARD_SAMPLES:
        x, y, z = forward(f32(yaw), f32(pitch))
        c = math.cos(f32(pitch))
        for got, want in ((x, math.cos(f32(yaw)) * c), (y, math.sin(f32(pitch))), (z, math.sin(f32(yaw)) * c)):
            assert abs(got - want) < 3e-7, (yaw, pitch, got, want)
    for yaw, pitch, half, u1, u2 in SPREAD_SAMPLES:
        fwd = forward(f32(yaw), f32(pitch))
        out = spread_cone(fwd, half, f32(u1), f32(u2))
        dot = sum(a * b for a, b in zip(fwd, out))
        assert abs(math.sqrt(sum(a * a for a in out)) - 1.0) < 3e-7, out
        assert dot >= math.cos(min(half, math.pi)) - 1e-6, (yaw, pitch, half, dot)
    for x0, v0, omega in SPRING_RUNS:
        x, v = f32(x0), f32(v0)
        step = f32(1.0 / 60.0)
        for n in range(1, SPRING_STEPS + 1):
            x, v = spring_step(x, v, omega, step)
            t = n * step
            want = (x0 + (v0 + omega * x0) * t) * math.exp(-omega * t)
            assert abs(x - want) < 1e-6, (x0, v0, omega, n, x, want)


def apply(path, blocks, write):
    """Returns (ok, changed). ok is False for a malformed block AND for a file whose set of blocks is not exactly the
    set HOMES gives it: a file with none (or a misspelled marker) must not pass, having compared nothing."""
    text = open(path, encoding="utf-8").read()
    lines = text.split("\n")
    out = []
    changed = False
    i = 0
    found = set()
    while i < len(lines):
        line = lines[i]
        stripped = line.strip()
        if stripped.startswith("// BEGIN GOLDEN "):
            name = stripped.split()[-1]
            if name not in blocks:
                print("%s: no generator for block '%s'" % (path, name))
                return False, False
            end = i + 1
            while end < len(lines) and lines[end].strip() != "// END GOLDEN " + name:
                end += 1
            if end >= len(lines):
                print("%s: block '%s' has no END marker" % (path, name))
                return False, False
            fresh = blocks[name]
            if lines[i:end + 1] != fresh:
                changed = True
            out.extend(fresh)
            found.add(name)
            i = end + 1
            continue
        out.append(line)
        i += 1

    expected = {name for name, home in HOMES.items() if home == os.path.basename(path)}
    if not expected:
        print("%s: no block of this generator lives in this file (HOMES in tools/aim_ref.py)" % path)
        return False, False
    if found != expected:
        for name in sorted(expected - found):
            print("%s: missing block '%s' (its // BEGIN GOLDEN marker is gone or misspelt)" % (path, name))
        for name in sorted(found - expected):
            print("%s: block '%s' belongs in another file" % (path, name))
        return False, False
    if write and changed:
        open(path, "w", encoding="utf-8", newline="\n").write("\n".join(out))
    return True, changed


def main(argv):
    sanity()
    blocks = all_blocks()
    if len(argv) >= 2 and argv[1] in ("--check", "--write"):
        write = argv[1] == "--write"
        ok_all = True
        for path in argv[2:]:
            ok, changed = apply(path, blocks, write)
            if not ok:
                ok_all = False
            elif changed and not write:
                print("%s: a golden block differs from tools/aim_ref.py; regenerate with --write" % path)
                ok_all = False
            elif changed:
                print("%s: rewritten" % path)
        return 0 if ok_all else 1
    for name in blocks:
        print("\n".join(blocks[name]))
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

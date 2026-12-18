#!/usr/bin/env python3
"""A transcription of src/core/Easing.cpp (and of the three DetMath functions it calls) in Python, and the source of
the golden table tests/test_tween.cpp pins.

WHY IT EXISTS. A tween is in the state hash while it exists, so its curve is part of what a replay reproduces and
may not depend on a C runtime's last bit. The table in the test is therefore not recorded from the C++ (that would
only say "this build agrees with itself"): it is produced here, by the same operations written again in another
language. Python floats are IEEE doubles evaluated one operation at a time with no contraction, and DetMath
evaluates in double and rounds to float once, so the two meet bit for bit on any conforming platform. This is the
method tests/test_detmath.cpp describes and tools/random_ref.py implements for the random numbers.

THE DETMATH PART is a transcription too (sincos, pow with its log and exp kernels), and it is checked here against
something it did not produce: libm's sin, cos and pow, to a tolerance a hundred times looser than a float ulp but
tight enough that a wrong coefficient shows. The easing part is checked against the curves' defining facts
(exact ends, Linear is the identity, a few closed-form midpoints).

USE.
    python3 tools/easing_ref.py                    print the golden block
    python3 tools/easing_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is generated
                                                   now (tools/check.sh docs runs this)
    python3 tools/easing_ref.py --write FILE...    rewrite the blocks inside FILE in place

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one by
hand: a row that disagrees with the C++ is a finding about the C++ or about this file, and the table is regenerated
from here, never from the code under test.
"""

import math
import os
import struct
import sys


# ---- float32 --------------------------------------------------------------------------------------------------

def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bits32(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def from_bits32(b):
    return struct.unpack("<f", struct.pack("<I", b))[0]


# ---- DetMath (src/core/DetMath.hpp), operation for operation ----------------------------------------------------

K_HALF_PI_C = 1.5707963267948966
K_TWO_PI = 6.283185307179586
K_TWO_OVER_PI = 0.6366197723675814
K_HALF_PI_HI = 1.5707963267341256
K_HALF_PI_LO = 6.077100506506192e-11
K_LN2_HI = 0.6931471803691238
K_LN2_LO = 1.9082149292705877e-10
K_INV_LN2 = 1.4426950408889634
K_SQRT_HALF = 0.7071067811865476
K_HUGE_ANGLE = 1073741824.0


def sin_kernel(r):
    r2 = r * r
    return r + r * r2 * (-1.0 / 6.0 + r2 * (1.0 / 120.0 + r2 * (-1.0 / 5040.0 + r2 * (1.0 / 362880.0 + r2 * (
        -1.0 / 39916800.0 + r2 * (1.0 / 6227020800.0 + r2 * (-1.0 / 1307674368000.0)))))))


def cos_kernel(r):
    r2 = r * r
    return 1.0 + r2 * (-1.0 / 2.0 + r2 * (1.0 / 24.0 + r2 * (-1.0 / 720.0 + r2 * (1.0 / 40320.0 + r2 * (
        -1.0 / 3628800.0 + r2 * (1.0 / 479001600.0 + r2 * (-1.0 / 87178291200.0 + r2 * (1.0 / 20922789888000.0))))))))


def reduce_angle(x):
    if not (abs(x) < K_HUGE_ANGLE):
        x = math.fmod(x, K_TWO_PI)
    k = math.floor(x * K_TWO_OVER_PI + 0.5)
    quadrant = int(k) & 3
    return (x - k * K_HALF_PI_HI) - k * K_HALF_PI_LO, quadrant


def sincos(x):
    """DetMath::sincos for a finite float x; returns (sin, cos) as floats."""
    assert math.isfinite(x)
    if x == 0.0:
        return x, 1.0
    r, quadrant = reduce_angle(x)
    sk = sin_kernel(r)
    ck = cos_kernel(r)
    if quadrant == 0:
        return f32(sk), f32(ck)
    if quadrant == 1:
        return f32(ck), f32(-sk)
    if quadrant == 2:
        return f32(-sk), f32(-ck)
    return f32(-ck), f32(sk)


def det_sin(angle):
    return sincos(f32(angle))[0]


def det_cos(angle):
    return sincos(f32(angle))[1]


def log_positive(v):
    m, k = math.frexp(v)
    if m < K_SQRT_HALF:
        m *= 2.0
        k -= 1
    s = (m - 1.0) / (m + 1.0)
    s2 = s * s
    t = s2 * (1.0 / 3.0 + s2 * (1.0 / 5.0 + s2 * (1.0 / 7.0 + s2 * (1.0 / 9.0 + s2 * (1.0 / 11.0 + s2 * (
        1.0 / 13.0 + s2 * (1.0 / 15.0 + s2 * (1.0 / 17.0 + s2 * (1.0 / 19.0 + s2 * (1.0 / 21.0 + s2 * (1.0 / 23.0)))))))))))
    dk = float(k)
    return dk * K_LN2_HI + ((2.0 * s + 2.0 * s * t) + dk * K_LN2_LO)


def exp_d(z):
    if z > 709.0:
        return math.inf
    if z < -745.0:
        return 0.0
    k = math.floor(z * K_INV_LN2 + 0.5)
    r = (z - k * K_LN2_HI) - k * K_LN2_LO
    p = 1.0 + r * (1.0 + r * (1.0 / 2.0 + r * (1.0 / 6.0 + r * (1.0 / 24.0 + r * (1.0 / 120.0 + r * (
        1.0 / 720.0 + r * (1.0 / 5040.0 + r * (1.0 / 40320.0 + r * (1.0 / 362880.0 + r * (1.0 / 3628800.0 + r * (
            1.0 / 39916800.0 + r * (1.0 / 479001600.0 + r * (1.0 / 6227020800.0 + r * (1.0 / 87178291200.0))))))))))))))
    return math.ldexp(p, int(k))


def det_pow(base, exponent):
    """DetMath::pow for a finite non-negative float base and a finite float exponent."""
    base = f32(base)
    exponent = f32(exponent)
    if exponent == 0.0 or base == 1.0:
        return 1.0
    assert base > 0.0 and math.isfinite(base) and math.isfinite(exponent)
    return f32(exp_d(exponent * log_positive(base)))


# ---- Easing (src/core/Easing.cpp) -------------------------------------------------------------------------------

K_PI = 3.141592653589793
K_HALF_PI = 1.5707963267948966
K_BACK_C1 = 1.70158
K_BACK_C2 = K_BACK_C1 * 1.525
K_BACK_C3 = K_BACK_C1 + 1.0
K_ELASTIC_C4 = (2.0 * K_PI) / 3.0
K_ELASTIC_C5 = (2.0 * K_PI) / 4.5
K_BOUNCE_N1 = 7.5625
K_BOUNCE_D1 = 2.75

FAMILIES = ["Quad", "Cubic", "Quart", "Quint", "Sine", "Expo", "Circ", "Back", "Elastic", "Bounce"]
MODES = ["In", "Out", "InOut"]
COUNT = 1 + 3 * len(FAMILIES)
NAMES = ["Linear"] + [m + f for f in FAMILIES for m in MODES]


def dsin(angle):
    return det_sin(angle)


def dcos(angle):
    return det_cos(angle)


def pow2(e):
    return det_pow(2.0, e)


def power(x, n):
    r = x
    for _ in range(1, n):
        r = r * x
    return r


def out_bounce(t):
    if t < 1.0 / K_BOUNCE_D1:
        return K_BOUNCE_N1 * t * t
    if t < 2.0 / K_BOUNCE_D1:
        t -= 1.5 / K_BOUNCE_D1
        return K_BOUNCE_N1 * t * t + 0.75
    if t < 2.5 / K_BOUNCE_D1:
        t -= 2.25 / K_BOUNCE_D1
        return K_BOUNCE_N1 * t * t + 0.9375
    t -= 2.625 / K_BOUNCE_D1
    return K_BOUNCE_N1 * t * t + 0.984375


def curve(kind, t):
    if kind == 0 or kind >= COUNT:
        return t
    family = (kind - 1) // 3
    mode = (kind - 1) % 3
    if family <= 3:
        n = family + 2
        scale = {2: 2.0, 3: 4.0, 4: 8.0, 5: 16.0}[n]
        if mode == 0:
            return power(t, n)
        if mode == 1:
            return 1.0 - power(1.0 - t, n)
        return scale * power(t, n) if t < 0.5 else 1.0 - power(-2.0 * t + 2.0, n) / 2.0
    if family == 4:  # Sine
        if mode == 0:
            return 1.0 - dcos(t * K_HALF_PI)
        if mode == 1:
            return dsin(t * K_HALF_PI)
        return -(dcos(K_PI * t) - 1.0) / 2.0
    if family == 5:  # Expo
        if mode == 0:
            return pow2(10.0 * t - 10.0)
        if mode == 1:
            return 1.0 - pow2(-10.0 * t)
        return pow2(20.0 * t - 10.0) / 2.0 if t < 0.5 else (2.0 - pow2(-20.0 * t + 10.0)) / 2.0
    if family == 6:  # Circ
        if mode == 0:
            return 1.0 - math.sqrt(1.0 - t * t)
        if mode == 1:
            return math.sqrt(1.0 - (t - 1.0) * (t - 1.0))
        if t < 0.5:
            return (1.0 - math.sqrt(1.0 - (2.0 * t) * (2.0 * t))) / 2.0
        return (math.sqrt(1.0 - (-2.0 * t + 2.0) * (-2.0 * t + 2.0)) + 1.0) / 2.0
    if family == 7:  # Back
        if mode == 0:
            return K_BACK_C3 * t * t * t - K_BACK_C1 * t * t
        if mode == 1:
            return 1.0 + K_BACK_C3 * power(t - 1.0, 3) + K_BACK_C1 * power(t - 1.0, 2)
        if t < 0.5:
            return (power(2.0 * t, 2) * ((K_BACK_C2 + 1.0) * (2.0 * t) - K_BACK_C2)) / 2.0
        return (power(2.0 * t - 2.0, 2) * ((K_BACK_C2 + 1.0) * (t * 2.0 - 2.0) + K_BACK_C2) + 2.0) / 2.0
    if family == 8:  # Elastic
        if mode == 0:
            return -pow2(10.0 * t - 10.0) * dsin((10.0 * t - 10.75) * K_ELASTIC_C4)
        if mode == 1:
            return pow2(-10.0 * t) * dsin((10.0 * t - 0.75) * K_ELASTIC_C4) + 1.0
        if t < 0.5:
            return -(pow2(20.0 * t - 10.0) * dsin((20.0 * t - 11.125) * K_ELASTIC_C5)) / 2.0
        return (pow2(-20.0 * t + 10.0) * dsin((20.0 * t - 11.125) * K_ELASTIC_C5)) / 2.0 + 1.0
    # Bounce
    if mode == 0:
        return 1.0 - out_bounce(1.0 - t)
    if mode == 1:
        return out_bounce(t)
    return (1.0 - out_bounce(1.0 - 2.0 * t)) / 2.0 if t < 0.5 else (1.0 + out_bounce(2.0 * t - 1.0)) / 2.0


def evaluate(kind, t):
    t = f32(t)
    if not (t > 0.0):
        return 0.0
    if t >= 1.0:
        return 1.0
    return f32(curve(kind, t))


# ---- the golden table -------------------------------------------------------------------------------------------

SAMPLES = [f32(i / 16.0) for i in range(17)] + [f32(0.001), f32(0.1), f32(1.0 / 3.0), f32(0.7), f32(0.999)]


def h32(v):
    return "0x%08Xu" % v


def block(name, lines):
    return ["// BEGIN GOLDEN %s" % name] + lines + ["// END GOLDEN %s" % name]


def gen_easing():
    out = ["constexpr size_t kEaseSamples = %d;" % len(SAMPLES),
           "constexpr uint32_t kEaseInputBits[kEaseSamples] = {" + ", ".join(h32(bits32(t)) for t in SAMPLES) + "};",
           "constexpr uint32_t kEaseGolden[%d][kEaseSamples] = {" % COUNT]
    for kind in range(COUNT):
        row = ", ".join(h32(bits32(evaluate(kind, t))) for t in SAMPLES)
        out.append("    {%s}, // %d %s" % (row, kind, NAMES[kind]))
    out.append("};")
    return block("easing", out)


HOMES = {"easing": "test_tween.cpp"}
GENERATORS = [gen_easing]


def all_blocks():
    result = {}
    for gen in GENERATORS:
        lines = gen()
        result[lines[0].split()[-1]] = lines
    assert set(result) == set(HOMES), "every generated block needs a home in HOMES: %s" % sorted(set(result) ^ set(HOMES))
    return result


def sanity():
    """Facts the transcription did not produce: libm for the DetMath part, closed forms for the curves."""
    for i in range(-400, 401):
        x = f32(i * 0.05)
        s, c = sincos(x)
        assert abs(s - math.sin(x)) < 2e-7 and abs(c - math.cos(x)) < 2e-7, (x, s, c)
    for i in range(-300, 301):
        e = f32(i * 0.05)
        p = det_pow(2.0, e)
        assert abs(p - 2.0 ** e) <= 2.0 ** e * 2e-7, (e, p)
    assert det_pow(2.0, 10.0) == 1024.0
    assert det_pow(2.0, 0.0) == 1.0
    assert abs(det_pow(10.0, 3.0) - 1000.0) <= 1000.0 * 2e-7
    assert len(NAMES) == COUNT == 31
    for kind in range(COUNT):
        assert evaluate(kind, 0.0) == 0.0 and evaluate(kind, 1.0) == 1.0, kind
        assert evaluate(kind, -1.0) == 0.0 and evaluate(kind, 2.0) == 1.0, kind
        assert evaluate(kind, float("nan")) == 0.0, kind
    for t in SAMPLES:
        assert evaluate(0, t) == t
    assert evaluate(1, 0.5) == 0.25            # InQuad
    assert evaluate(2, 0.5) == 0.75            # OutQuad
    assert evaluate(3, 0.5) == 0.5             # InOutQuad is continuous at the middle
    assert evaluate(4, 0.5) == 0.125           # InCubic
    assert evaluate(7, 0.5) == 0.0625          # InQuart
    assert evaluate(10, 0.5) == 0.03125        # InQuint
    assert abs(evaluate(14, 0.5) - 0.7071068) < 1e-6   # OutSine: sin(pi/4)
    assert abs(evaluate(15, 0.5) - 0.5) < 1e-6         # InOutSine
    assert evaluate(22, 0.5) < 0.0             # InBack dips below 0 before it rises
    assert abs(evaluate(29, 0.5) - 0.765625) < 1e-6   # OutBounce at 0.5: the second arc
    for kind in (3, 6, 9, 12, 15, 18, 21):
        assert abs(evaluate(kind, 0.5) - 0.5) < 1e-6, (kind, evaluate(kind, 0.5))
    # Every curve is monotone non-decreasing except the ones that overshoot on purpose.
    overshoot = {22, 23, 24, 25, 26, 27, 28, 29, 30}
    for kind in range(COUNT):
        if kind in overshoot:
            continue
        previous = 0.0
        for i in range(1, 256):
            v = evaluate(kind, i / 256.0)
            assert v >= previous - 1e-7, (kind, i, v, previous)
            previous = v


def apply(path, blocks, write):
    """Returns (ok, changed). ok is False for a malformed block AND for a file whose set of blocks is not exactly the
    set HOMES gives it: a file with none (or a misspelled marker) used to pass, having compared nothing."""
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
        print("%s: no block of this generator lives in this file (HOMES in tools/easing_ref.py)" % path)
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
                print("%s: a golden block differs from tools/easing_ref.py; regenerate with --write" % path)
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

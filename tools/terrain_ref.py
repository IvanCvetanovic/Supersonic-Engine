#!/usr/bin/env python3
"""A transcription of TerrainGenerator::SampleHeight (src/core/TerrainGenerator.cpp) and of the three DetMath operations
it calls, in Python: the source of the golden blocks tests/test_heightfield.cpp (and, from S25 step 2, tests/test_heightmap.cpp)
pin.

WHY IT EXISTS. The procedural terrain's height is a function of the simulation: a heightfield collider is built from it, a
body rests on it, and the bodies' bits are in the state hash. It used to be `(std::sin(x * 0.2f) + std::cos(z * 0.2f)) * scale`,
that is libm's last bit, which differs from one C runtime to the next (docs/planning/2026-09-10-cross-platform-determinism.md);
S25 step 1 moved it onto DetMath::sin and DetMath::cos. The table the test holds is therefore not recorded from the C++ (that would
only say "this build agrees with itself"): it is produced here, by the same operations written again in another language. Python
floats are IEEE doubles evaluated one operation at a time with no contraction, DetMath evaluates in double and rounds to float once,
and every float operation of the expression (a product, a sum, a product) is exactly representable in a double before its one
rounding, so the two meet bit for bit on any conforming platform. This is the method tools/easing_ref.py and tools/random_ref.py
use; the DetMath part below is a copy of easing_ref.py's, because `python -I` (how tools/check.sh runs these) does not put this
folder on the import path.

THE ROWS where glibc's sinf or cosf and DetMath disagree were found by `--scan` (Linux with a glibc only, a measurement and never part
of `--check`): they are the rows that FAIL on the libm expression, which is what makes the table a test of the change and not of the
arithmetic. On glibc 2.39 (Ubuntu 24.04), of the 65,537 integer and half-integer coordinates in [-16384, 16384] 1,730 differ in one of
the two functions, none of the integers in [-32, 31] (so the editor's default 64 x 64 terrain does not move there) and 26 of the 4,225
vertices of a 65 x 65 grid at scale 0.6.

THE HEIGHTMAP PART (S25 step 2) is the same arrangement for src/core/HeightmapImage.cpp: Heightmap::HeightOf, the one expression that
turns a sample into a height (`float(double(sample) * double(scale) / double(maxSample))`: the product of a 16-bit integer and a float
is exact in a double, so the two roundings are the division's and the final float's, which Python's floats do the same way), and
Heightmap::ContentHash (FNV-1a 64 over the size, the white and every sample) of the two committed fixtures, whose samples are written
here by formula and by tools/make_heightmap.py again; the C++ test decodes the files and compares, so a formula that drifts between the
two tools shows as a failing row.

USE.
    python3 tools/terrain_ref.py                    print the golden blocks
    python3 tools/terrain_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is generated now
                                                    (tools/check.sh docs runs this)
    python3 tools/terrain_ref.py --write FILE...    rewrite the blocks inside FILE in place
    python3 tools/terrain_ref.py --scan             list where this machine's sinf and cosf differ from DetMath (informational)

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one by hand: a row that
disagrees with the C++ is a finding about the C++ or about this file, and the table is regenerated from here, never from the code
under test.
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


# ---- DetMath (src/core/DetMath.hpp), operation for operation ----------------------------------------------------

K_TWO_PI = 6.283185307179586
K_TWO_OVER_PI = 0.6366197723675814
K_HALF_PI_HI = 1.5707963267341256
K_HALF_PI_LO = 6.077100506506192e-11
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


# ---- TerrainGenerator (src/core/TerrainGenerator.cpp) -----------------------------------------------------------

F_0_2 = f32(0.2)


def sample_height(x, z, scale):
    """(DetMath::sin(x * 0.2f) + DetMath::cos(z * 0.2f)) * scale, every operation one float operation."""
    sx = sincos(f32(x * F_0_2))[0]
    cz = sincos(f32(z * F_0_2))[1]
    return f32(f32(sx + cz) * scale)


def coordinate(index, extent):
    """static_cast<float>(index) - static_cast<float>(extent) * 0.5f, the grid's local coordinate."""
    return f32(f32(index) - f32(extent) * 0.5)


def grid_heights(width, depth, scale):
    xs = [coordinate(i, width) for i in range(width)]
    zs = [coordinate(i, depth) for i in range(depth)]
    return [sample_height(x, z, scale) for z in zs for x in xs]


FNV_OFFSET = 14695981039346656037
FNV_PRIME = 1099511628211
MASK64 = (1 << 64) - 1


def fnv1a64(data):
    h = FNV_OFFSET
    for byte in data:
        h = ((h ^ byte) * FNV_PRIME) & MASK64
    return h


def grid_hash(width, depth, scale):
    """FNV-1a 64 over the little-endian bytes of every height's float bits, row by row (z outer), as the test computes it."""
    return fnv1a64(b"".join(struct.pack("<f", h) for h in grid_heights(width, depth, scale)))


# ---- Heightmap (src/core/HeightmapImage.cpp) --------------------------------------------------------------------------

def height_of(sample, max_sample, scale):
    """Heightmap::HeightOf: float(double(sample) * double(scale) / double(maxSample)). scale is a float (a binary32 value)."""
    return f32(sample * scale / max_sample)


def content_hash(width, depth, max_sample, samples):
    """Heightmap::ContentHash."""
    h = FNV_OFFSET
    for value in (width, depth, max_sample):
        for i in range(4):
            h = ((h ^ ((value >> (8 * i)) & 0xFF)) * FNV_PRIME) & MASK64
    for sample in samples:
        h = ((h ^ (sample & 0xFF)) * FNV_PRIME) & MASK64
        h = ((h ^ (sample >> 8)) * FNV_PRIME) & MASK64
    return h if h != 0 else 1


def ramp16_samples():
    """tests/fixtures/heightmap/ramp16.png and ramp16.r16 (tools/make_heightmap.py writes them from the same formula): 8 x 6."""
    return 8, 6, 65535, [x * 7000 + z * 300 for z in range(6) for x in range(8)]


def steps8_samples():
    """tests/fixtures/heightmap/steps8.png: 6 x 4, 8 bits, columns 0, 51, 102, 153, 204, 255."""
    return 6, 4, 255, [x * 51 for z in range(4) for x in range(6)]


# (sample, white) pairs and scales of the conversion table: the ends, the byte boundaries, the middle, and a few in between.
CONVERSION_16 = [0, 1, 2, 255, 256, 257, 4095, 21845, 32767, 32768, 40000, 65534, 65535]
CONVERSION_8 = [0, 1, 51, 85, 127, 128, 254, 255]
CONVERSION_SCALES = [0.6, 1.0, 2.5, 100.0, -1.5, 0.001, 33.3]


# ---- the rows ----------------------------------------------------------------------------------------------------

# Where a height is (x, z, scale). Ordinary coordinates first, then the ones where glibc 2.39's sinf (x) or cosf (z) differs from
# DetMath's by a last bit (found by --scan). The other axis of such a row is a carrier chosen so that the sum does not absorb the
# one-bit difference (a z of 0 would add the sine to 1.0, whose ulp is four times the sine's), then both at once and the far
# ends of the largest grid.
ORDINARY = [
    (0.0, 0.0, 0.6), (1.0, 0.0, 0.6), (0.0, 1.0, 0.6), (-32.0, -32.0, 0.6), (31.0, 31.0, 0.6), (7.0, -13.0, 1.0),
    (-0.5, 0.5, 2.5), (100.0, -100.0, 0.6), (3.5, 9.5, 0.25), (f32(3.14159), f32(-2.71828), 1.0),
]
SIN_DIFFERS = [14.5, -14.5, 78.0, 113.0, 138.5, 170.0, -16290.5]
COS_DIFFERS = [52.5, 88.0, 136.5, 179.0, 246.0, 255.5]
CARRIERS_FOR_SIN = [7.5, 8.0, -8.0, 7.0]       # cos(z * 0.2) is small there: the difference is not absorbed in the sum
CARRIERS_FOR_COS = [0.0, 15.5, -16.0]     # sin(x * 0.2) is small or negative there

# (width, depth, scale) of whole grids hashed, the editor's default 64 x 64 first, then odd sizes where half-integer coordinates arise.
GRIDS = [(64, 64, 0.6), (65, 65, 0.6), (65, 65, 1.0), (129, 129, 0.6), (257, 33, 2.5), (200, 200, 0.6)]


def rows():
    out = list(ORDINARY)
    for i, v in enumerate(SIN_DIFFERS):
        out.append((v, CARRIERS_FOR_SIN[i % len(CARRIERS_FOR_SIN)], 0.6))
    for i, v in enumerate(COS_DIFFERS):
        out.append((CARRIERS_FOR_COS[i % len(CARRIERS_FOR_COS)], v, 0.6))
    out.append((14.5, 52.5, 0.6))
    out.append((-16290.5, -16378.0, 1.0))
    return [(f32(x), f32(z), f32(s)) for x, z, s in out]


def h32(v):
    return "0x%08Xu" % v


def h64(v):
    return "0x%016Xull" % v


def block(name, lines):
    return ["// BEGIN GOLDEN %s" % name] + lines + ["// END GOLDEN %s" % name]


def gen_terrain():
    table = rows()
    out = ["constexpr size_t kHeightRows = %d;" % len(table),
           "// x, z and scale as float bits, then the height's bits.",
           "constexpr uint32_t kHeightGolden[kHeightRows][4] = {"]
    for x, z, s in table:
        out.append("    {%s, %s, %s, %s}," % (h32(bits32(x)), h32(bits32(z)), h32(bits32(s)),
                                             h32(bits32(sample_height(x, z, s)))))
    out.append("};")
    out.append("constexpr size_t kGridRows = %d;" % len(GRIDS))
    out.append("// width, depth, scale bits, then the FNV-1a 64 of every height's bits, row by row.")
    out.append("struct GridGolden { uint32_t width, depth, scale; uint64_t hash; };")
    out.append("constexpr GridGolden kGridGolden[kGridRows] = {")
    for w, d, s in GRIDS:
        s = f32(s)
        out.append("    {%du, %du, %s, %s}," % (w, d, h32(bits32(s)), h64(grid_hash(w, d, s))))
    out.append("};")
    return block("terrain", out)


def gen_heightmap():
    out = ["constexpr size_t kConversionRows = %d;" % (len(CONVERSION_SCALES) * (len(CONVERSION_16) + len(CONVERSION_8))),
           "// sample, white, scale bits, then the height's bits: Heightmap::HeightOf.",
           "constexpr uint32_t kConversionGolden[kConversionRows][4] = {"]
    for scale in CONVERSION_SCALES:
        scale = f32(scale)
        for samples, white in ((CONVERSION_16, 65535), (CONVERSION_8, 255)):
            for sample in samples:
                out.append("    {%du, %du, %s, %s}," % (sample, white, h32(bits32(scale)), h32(bits32(height_of(sample, white, scale)))))
    out.append("};")
    w, d, white, samples = ramp16_samples()
    out.append("// Heightmap::ContentHash of the two fixtures: width, depth, white, hash.")
    out.append("constexpr uint64_t kRamp16Hash = %s;" % h64(content_hash(w, d, white, samples)))
    w2, d2, white2, samples2 = steps8_samples()
    out.append("constexpr uint64_t kSteps8Hash = %s;" % h64(content_hash(w2, d2, white2, samples2)))
    return block("heightmap", out)


HOMES = {"terrain": "test_heightfield.cpp", "heightmap": "test_heightmap.cpp"}
GENERATORS = [gen_terrain, gen_heightmap]


def all_blocks():
    result = {}
    for gen in GENERATORS:
        lines = gen()
        result[lines[0].split()[-1]] = lines
    assert set(result) == set(HOMES), "every generated block needs a home in HOMES: %s" % sorted(set(result) ^ set(HOMES))
    return result


def sanity():
    """Facts the transcription did not produce: libm (double) for the DetMath part, closed forms for the expression."""
    for i in range(-400, 401):
        x = f32(i * 0.05)
        s, c = sincos(x)
        assert abs(s - math.sin(x)) < 2e-7 and abs(c - math.cos(x)) < 2e-7, (x, s, c)
    assert sample_height(0.0, 0.0, 0.6) == f32(0.6)                  # sin 0 = 0, cos 0 = 1
    assert sample_height(0.0, 0.0, 0.0) == 0.0
    assert coordinate(0, 64) == -32.0 and coordinate(63, 64) == 31.0
    assert coordinate(0, 65) == -32.5 and coordinate(64, 65) == 31.5
    for x in range(-40, 41):
        assert abs(sample_height(float(x), 0.0, 1.0)) <= 2.0          # |sin| + |cos| <= 2, times a scale of 1
    assert fnv1a64(b"") == FNV_OFFSET
    assert fnv1a64(b"a") == 0xAF63DC4C8601EC8C                       # the published FNV-1a 64 vector
    assert fnv1a64(b"foobar") == 0x85944171F73967E8                  # and another
    assert len(set(rows())) == len(rows()), "a row is listed twice"
    # the conversion: black is 0, white is exactly the scale (8 bits and 16), the middle is about half, and the sign follows the scale
    for scale in CONVERSION_SCALES:
        scale = f32(scale)
        for white in (255, 65535):
            assert height_of(0, white, scale) == 0.0
            assert height_of(white, white, scale) == scale
            assert abs(height_of(white // 2, white, scale) - scale / 2) <= abs(scale) / white
    assert len(ramp16_samples()[3]) == 8 * 6 and len(steps8_samples()[3]) == 6 * 4
    assert max(ramp16_samples()[3]) < 65536 and max(steps8_samples()[3]) == 255


def apply(path, blocks, write):
    """Returns (ok, changed). ok is False for a malformed block AND for a file whose set of blocks is not exactly the set HOMES
    gives it: a file with none (or a misspelled marker) would pass having compared nothing."""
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
        print("%s: no block of this generator lives in this file (HOMES in tools/terrain_ref.py)" % path)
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


def scan():
    """Where this machine's libm sinf / cosf of x * 0.2f differ from DetMath's (Linux, glibc, ctypes): informational."""
    import ctypes
    import ctypes.util
    name = ctypes.util.find_library("m")
    if not name:
        print("scan: no libm found")
        return 1
    libm = ctypes.CDLL(name)
    for fn in ("sinf", "cosf"):
        getattr(libm, fn).restype = ctypes.c_float
        getattr(libm, fn).argtypes = [ctypes.c_float]
    sin_rows, cos_rows = [], []
    for i in range(-32768, 32769):
        x = i * 0.5
        a = f32(x * F_0_2)
        s, c = sincos(a)
        if bits32(s) != bits32(libm.sinf(a)):
            sin_rows.append(x)
        if bits32(c) != bits32(libm.cosf(a)):
            cos_rows.append(x)
    print("sinf differs at %d of 65537 coordinates, cosf at %d" % (len(sin_rows), len(cos_rows)))
    print("sin, |x| <= 256: %s" % [x for x in sin_rows if abs(x) <= 256])
    print("cos, |x| <= 256: %s" % [x for x in cos_rows if abs(x) <= 256])
    for w, d, s in [(64, 64, 0.6), (65, 65, 0.6), (129, 129, 0.6), (257, 257, 0.6), (513, 513, 0.6), (1025, 1025, 0.6)]:
        xs = [coordinate(i, w) for i in range(w)]
        zs = [coordinate(i, d) for i in range(d)]
        sx = [(sincos(f32(x * F_0_2))[0], libm.sinf(f32(x * F_0_2))) for x in xs]
        cz = [(sincos(f32(z * F_0_2))[1], libm.cosf(f32(z * F_0_2))) for z in zs]
        scale = f32(s)
        moved = 0
        for zi in range(d):
            for xi in range(w):
                a = f32(f32(sx[xi][0] + cz[zi][0]) * scale)
                b = f32(f32(sx[xi][1] + cz[zi][1]) * scale)
                if bits32(a) != bits32(b):
                    moved += 1
        print("grid %dx%d scale %.1f: %d of %d heights differ from libm's" % (w, d, s, moved, w * d))
    return 0


def main(argv):
    sanity()
    if len(argv) >= 2 and argv[1] == "--scan":
        return scan()
    blocks = all_blocks()
    if len(argv) >= 2 and argv[1] in ("--check", "--write"):
        write = argv[1] == "--write"
        ok_all = True
        for path in argv[2:]:
            ok, changed = apply(path, blocks, write)
            if not ok:
                ok_all = False
            elif changed and not write:
                print("%s: a golden block differs from tools/terrain_ref.py; regenerate with --write" % path)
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

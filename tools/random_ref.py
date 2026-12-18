#!/usr/bin/env python3
"""A transcription of src/core/RandomService.{hpp,cpp} in Python, and the source of the golden tables
tests/test_random.cpp and tests/test_particles.cpp pin.

WHY IT EXISTS. The engine's random numbers have to be the same bits on every compiler, standard library and CPU
(the determinism rule), and a table recorded from the C++ itself would only ever say "this build agrees with
itself". This file is the other half: SplitMix64 written out again in a different language, in arbitrary-
precision integers masked to 64 bits, operation for operation. Python's integers cannot overflow, wrap or be
contracted, and its floats are IEEE doubles that this file rounds to float32 after every single operation (the
same thing a C++ build with floating-point contraction off does, which CMakeLists.txt turns on for the whole
engine), so what it prints is what any conforming platform computes. It is the method tests/test_detmath.cpp
describes for DetMath ("produced by a Python transcription ... operation for operation"); that file's generator
(detmath_ref.py) was never committed, and this one is, so the next person can regenerate a table instead of
trusting one.

USE.
    python3 tools/random_ref.py                    print every golden block
    python3 tools/random_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is
                                                   generated now (tools/check.sh docs runs this)
    python3 tools/random_ref.py --write FILE...    rewrite the blocks inside FILE in place

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one
by hand: a row that disagrees with the C++ is a finding about the C++ or about this file, and the table is
regenerated from here, never from the code under test.
"""

import os
import struct
import sys

MASK = (1 << 64) - 1
GAMMA = 0x9E3779B97F4A7C15


# ---- the primitive --------------------------------------------------------------------------------------------

def mix64(x):
    x &= MASK
    x = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & MASK
    x = ((x ^ (x >> 27)) * 0x94D049BB133111EB) & MASK
    return (x ^ (x >> 31)) & MASK


def hash_(key, counter):
    return mix64((key + counter * GAMMA) & MASK)


def name_key(name):
    h = 0xCBF29CE484222325
    for byte in name.encode("utf-8"):
        h ^= byte
        h = (h * 0x100000001B3) & MASK
    return h


def stream_key(name, salt):
    return hash_(name_key(name), salt)


def unit_float(bits):
    # (u32 >> 8) * 2^-24: both the integer and the product are exact in a double, and in a float.
    return ((bits >> 32) >> 8) * 2.0 ** -24


def unit_double(bits):
    return (bits >> 11) * 2.0 ** -53


# ---- float32, one operation at a time -------------------------------------------------------------------------

def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bits32(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def bits64(x):
    return struct.unpack("<Q", struct.pack("<d", x))[0]


def from_bits32(b):
    return struct.unpack("<f", struct.pack("<I", b))[0]


class Stream:
    def __init__(self, state):
        self.state = state & MASK

    def next_u64(self):
        self.state = (self.state + GAMMA) & MASK
        return mix64(self.state)

    def next_u32(self):
        return self.next_u64() >> 32

    def unit(self):
        return unit_float(self.next_u64())

    def unit_double(self):
        return unit_double(self.next_u64())

    def range(self, a, b):
        if a == b:
            return a
        lo, hi = (a, b) if a < b else (b, a)
        u = self.unit()
        span = f32(hi - lo)
        # No clamp to hi: for a finite span the rounded sum cannot pass it (RandomStream::Range says why).
        return f32(lo + f32(u * span))

    def below(self, bound):
        if bound <= 1:
            return 0
        product = self.next_u32() * bound
        low = product & 0xFFFFFFFF
        if low < bound:
            threshold = ((1 << 32) - bound) % bound
            while low < threshold:
                product = self.next_u32() * bound
                low = product & 0xFFFFFFFF
        return product >> 32

    def int_range(self, lo, hi):
        if lo == hi:
            return lo
        if lo > hi:
            lo, hi = hi, lo
        span = hi - lo + 1
        if span == 1 << 32:
            return lo + self.next_u32()
        return lo + self.below(span)

    def chance(self, p):
        return self.unit() < p

    def shuffle(self, items):
        for index in range(len(items) - 1, 0, -1):
            j = self.below(index + 1)
            items[index], items[j] = items[j], items[index]


def service_stream(root, name, salt):
    """What RandomService::Stream(name, salt) creates, for a service whose root seed is `root`."""
    return Stream(mix64(root ^ stream_key(name, salt)))


# The salt of an entity that has no stable id: RandomService::kIndexSaltFlag | (index + 1).
INDEX_SALT_FLAG = 1 << 62


def index_salt(index):
    return INDEX_SALT_FLAG | (index + 1)


def particle_key(root, salt):
    return hash_(mix64(root ^ name_key("particles")), salt)


def particle_seed_key(seed):
    # X6: an emitter with a seed of its own reads neither the run's seed nor the entity.
    return hash_(mix64(seed ^ name_key("particles.seed")), 0)


def particle_shape_draws(key, spawn):
    # X6: the shape's stream, eight counters a spawn (position 0-2, direction 3-5, speed 6, 7 spare).
    shape_key = mix64(key ^ name_key("particles.shape"))
    return [unit_float(hash_(shape_key, 8 * spawn + i)) for i in range(8)]


def particle_velocity(root, salt, spawn, vr):
    return particle_velocity_from_key(particle_key(root, salt), spawn, vr)


def particle_velocity_from_key(key, spawn, vr):
    u = [unit_float(hash_(key, 3 * spawn + j)) for j in range(3)]
    x = f32(f32(u[0] - 0.5) * vr[0])
    y = f32(f32(u[1] * vr[1]) + 0.5)
    z = f32(f32(u[2] - 0.5) * vr[2])
    return x, y, z


# ---- C++ text -------------------------------------------------------------------------------------------------

def h64(v):
    return "0x%016Xull" % v


def h32(v):
    return "0x%08Xu" % v


def block(name, lines):
    return ["// BEGIN GOLDEN %s" % name] + lines + ["// END GOLDEN %s" % name]


INT_MIN = -(1 << 31)
INT_MAX = (1 << 31) - 1
DRAW_STATE = 0x0123456789ABCDEF


def gen_splitmix():
    seeds = [0, 1, 0x123456789ABCDEF0, 0xFFFFFFFFFFFFFFFF]
    out = ["constexpr uint64_t kSplitMixSeeds[4] = {%s};" % ", ".join(h64(s) for s in seeds),
           "constexpr uint64_t kSplitMixOutputs[4][16] = {"]
    for seed in seeds:
        s = Stream(seed)
        out.append("    {" + ", ".join(h64(s.next_u64()) for _ in range(16)) + "},")
    out.append("};")
    return block("splitmix", out)


def gen_hash():
    rows = [(0, 0), (0, 1), (1, 0), (1, 1), (0x123456789ABCDEF0, 5), (0xFFFFFFFFFFFFFFFF, 1),
            (0xDEADBEEFCAFEF00D, 1000000), (1 << 63, 2), (GAMMA, 0xFFFFFFFFFFFFFFFF), (name_key("particles"), 12)]
    out = ["struct HashRow { uint64_t key; uint64_t counter; uint64_t expected; };",
           "constexpr HashRow kHashRows[] = {"]
    for key, counter in rows:
        out.append("    {%s, %s, %s}," % (h64(key), h64(counter), h64(hash_(key, counter))))
    out.append("};")
    return block("hash", out)


def gen_unit():
    inputs = [0, 1, 0x00000000FFFFFFFF, 0x0000010000000000, 0x0000020000000000, 0x0000800000000000,
              0x0000000000000800, 0x00000000000007FF, 0x4000000000000000, 0x7FFFFFFFFFFFFFFF,
              0x8000000000000000, 0xFFFFFF0000000000, 0xFFFFFFFF00000000, 0xFFFFFFFFFFFFFFFF]
    out = ["struct UnitRow { uint64_t bits; uint32_t floatBits; uint64_t doubleBits; };",
           "constexpr UnitRow kUnitRows[] = {"]
    for bits in inputs:
        out.append("    {%s, %s, %s}," % (h64(bits), h32(bits32(unit_float(bits))), h64(bits64(unit_double(bits)))))
    out.append("};")
    return block("unit", out)


def gen_namekey():
    names = ["", "a", "foobar", "particles", "jitter", "spawn", "loot table"]
    out = ["struct NameRow { const char* name; uint64_t expected; };", "constexpr NameRow kNameRows[] = {"]
    for n in names:
        out.append('    {"%s", %s},' % (n, h64(name_key(n))))
    out.append("};")
    return block("namekey", out)


def gen_streams():
    rows = [(0, "alpha", 0), (0, "alpha", 1), (0, "alpha", 7), (0, "beta", 0), (1, "alpha", 0),
            (0xFFFFFFFFFFFFFFFF, "alpha", 0), (0x123456789ABCDEF0, "jitter", index_salt(3)), (0, "", 0)]
    out = ["struct StreamRow { uint64_t root; const char* name; uint64_t salt; uint64_t key; uint64_t initial; "
           "uint64_t first[4]; };",
           "constexpr StreamRow kStreamRows[] = {"]
    for root, name, salt in rows:
        key = stream_key(name, salt)
        s = service_stream(root, name, salt)
        initial = s.state
        first = [s.next_u64() for _ in range(4)]
        out.append('    {%s, "%s", %s, %s, %s, {%s}},' % (h64(root), name, h64(salt), h64(key), h64(initial),
                                                          ", ".join(h64(v) for v in first)))
    out.append("};")
    return block("streams", out)


def gen_draws():
    out = ["// All from a stream whose state starts at %s." % h64(DRAW_STATE)]
    s = Stream(DRAW_STATE)
    out.append("constexpr uint32_t kDrawU32[8] = {%s};" % ", ".join(h32(s.next_u32()) for _ in range(8)))
    s = Stream(DRAW_STATE)
    out.append("constexpr uint32_t kDrawUnit[8] = {%s};" % ", ".join(h32(bits32(s.unit())) for _ in range(8)))
    s = Stream(DRAW_STATE)
    out.append("constexpr uint64_t kDrawUnitDouble[8] = {%s};" %
               ", ".join(h64(bits64(s.unit_double())) for _ in range(8)))
    s = Stream(DRAW_STATE)
    mask = 0
    for i in range(16):
        if s.chance(f32(0.25)):
            mask |= 1 << i
    out.append("constexpr uint32_t kChanceQuarterMask = %s;   // bit i set when draw i of Chance(0.25f) was true" %
               h32(mask))
    s = Stream(DRAW_STATE)
    mask = 0
    for i in range(16):
        if s.chance(f32(0.0)):
            mask |= 1 << i
    assert mask == 0
    return block("draws", out)


def gen_range():
    cases = [(0.0, 1.0), (5.0, 2.0), (2.0, 5.0), (3.0, 3.0), (-1.0, 1.0), (0.0, 16777216.0),
             (-1e38, 1e38), (-1.0, 1e-8), (0.1, 0.3)]
    out = ["struct RangeRow { uint32_t aBits; uint32_t bBits; uint32_t first[4]; int draws; };",
           "constexpr RangeRow kRangeRows[] = {   // `first`: four draws in a row from the stream above"]
    for a, b in cases:
        a32, b32 = f32(a), f32(b)
        s = Stream(DRAW_STATE)
        first = [bits32(s.range(a32, b32)) for _ in range(4)]
        draws = 0 if a32 == b32 else 4
        out.append("    {%s, %s, {%s}, %d}," % (h32(bits32(a32)), h32(bits32(b32)),
                                                ", ".join(h32(v) for v in first), draws))
    out.append("};")
    return block("range", out)


def gen_intrange():
    cases = [(1, 6), (6, 1), (-3, 3), (0, 99), (INT_MIN, INT_MAX), (INT_MAX - 1, INT_MAX), (INT_MIN, INT_MIN),
             (INT_MIN, INT_MIN + 1), (0, INT_MAX), (INT_MIN, 0), (7, 7)]
    out = ["struct IntRangeRow { int lo; int hi; int first[8]; };",
           "constexpr IntRangeRow kIntRangeRows[] = {   // eight draws in a row from the stream above"]
    for lo, hi in cases:
        s = Stream(DRAW_STATE)
        first = [s.int_range(lo, hi) for _ in range(8)]
        lo_text = "INT_MIN" if lo == INT_MIN else ("INT_MAX" if lo == INT_MAX else str(lo))
        hi_text = "INT_MIN" if hi == INT_MIN else ("INT_MAX" if hi == INT_MAX else str(hi))

        def lit(v):
            if v == INT_MIN:
                return "INT_MIN"
            if v == INT_MAX:
                return "INT_MAX"
            return str(v)
        out.append("    {%s, %s, {%s}}," % (lo_text, hi_text, ", ".join(lit(v) for v in first)))
    out.append("};")
    # The histogram: 600,000 draws of IntRange(1, 6), integer-only so it is the same everywhere.
    s = Stream(DRAW_STATE)
    counts = [0] * 6
    for _ in range(600000):
        counts[s.int_range(1, 6) - 1] += 1
    out.append("constexpr int kDieHistogram[6] = {%s};   // IntRange(1, 6) x 600000 from the stream above" %
               ", ".join(str(c) for c in counts))
    return block("intrange", out)


def gen_shuffle():
    s = Stream(DRAW_STATE)
    order = list(range(10))
    s.shuffle(order)
    out = ["constexpr int kShuffleTen[10] = {%s};   // Shuffle of 0..9 from the stream above" %
           ", ".join(str(v) for v in order)]
    s = Stream(DRAW_STATE)
    counts = [[0] * 10 for _ in range(10)]   # counts[element][position]
    for _ in range(1000):
        items = list(range(10))
        s.shuffle(items)
        for position, element in enumerate(items):
            counts[element][position] += 1
    out.append("constexpr int kShuffleCounts[10][10] = {   // 1000 shuffles in a row: [element][position]")
    for row in counts:
        out.append("    {" + ", ".join("%3d" % c for c in row) + "},")
    out.append("};")
    return block("shuffle", out)


def gen_particles():
    root, salt = 0, index_salt(3)
    vr = (f32(1.7), f32(3.3), f32(0.9))
    out = ["// rootSeed 0, an entity with no stable id at index 3, velocityRange (1.7, 3.3, 0.9): the first eight",
           "// initial velocities, as float bit patterns, for the k-th spawn k = 0..7.",
           "constexpr uint32_t kFirstEightVelocities[8][3] = {"]
    for k in range(8):
        x, y, z = particle_velocity(root, salt, k, vr)
        out.append("    {%s, %s, %s}," % (h32(bits32(x)), h32(bits32(y)), h32(bits32(z))))
    out.append("};")
    # And the same draws under another seed, to show the seed is in the key.
    x, y, z = particle_velocity(5, salt, 0, vr)
    out.append("constexpr uint32_t kSeedFiveFirstVelocity[3] = {%s, %s, %s};" % (h32(bits32(x)), h32(bits32(y)), h32(bits32(z))))
    # X6: an emitter whose own `seed` is 7. The key is the seed's alone, so the k-th spawn is the same under any run seed and
    # on any entity: three Legacy velocities (k = 0..2) and the shape stream's eight draws for k = 0 and 1.
    key = particle_seed_key(7)
    out.append("constexpr uint64_t kSeedSevenKey = 0x%016Xull;" % key)
    out.append("constexpr uint32_t kSeedSevenVelocities[3][3] = {")
    for k in range(3):
        x, y, z = particle_velocity_from_key(key, k, vr)
        out.append("    {%s, %s, %s}," % (h32(bits32(x)), h32(bits32(y)), h32(bits32(z))))
    out.append("};")
    out.append("constexpr uint32_t kSeedSevenShapeDraws[2][8] = {")
    for k in range(2):
        draws = particle_shape_draws(key, k)
        out.append("    {" + ", ".join(h32(bits32(d)) for d in draws) + "},")
    out.append("};")
    return block("particles", out)


def gen_bytes():
    # RandomService::ToBytes for a run claimed with seed 5 (so the root is 5 and so is the claimed seed), streams "a"
    # (salt 0) and "b" (salt 1) each drawn once. Layout: magic, root seed, claimed seed, flags, stream count, then
    # (key, state) per stream in ascending key order, every integer little-endian.
    root = 5
    streams = {}
    for name, salt in (("a", 0), ("b", 1)):
        s = service_stream(root, name, salt)
        s.next_u64()
        streams[stream_key(name, salt)] = s.state
    claimed = root
    data = b"SRN1" + struct.pack("<Q", root) + struct.pack("<Q", claimed) + bytes([1]) + struct.pack("<Q", len(streams))
    for key in sorted(streams):
        data += struct.pack("<QQ", key, streams[key])
    out = ['constexpr const char* kBytesHex = "%s";   // claimed with 5, "a" and "b"(salt 1) drawn once each' %
           data.hex()]
    return block("bytes", out)


# Which test file each block lives in. A block that is not in its home, or a home that lacks one of its blocks, is a
# failure: without this, a marker that was renamed or deleted made the check pass having compared nothing.
HOMES = {
    "splitmix": "test_random.cpp", "hash": "test_random.cpp", "unit": "test_random.cpp",
    "namekey": "test_random.cpp", "streams": "test_random.cpp", "draws": "test_random.cpp",
    "range": "test_random.cpp", "intrange": "test_random.cpp", "shuffle": "test_random.cpp",
    "bytes": "test_random.cpp", "particles": "test_particles.cpp",
}

GENERATORS = [gen_splitmix, gen_hash, gen_unit, gen_namekey, gen_streams, gen_draws, gen_range, gen_intrange,
              gen_shuffle, gen_particles, gen_bytes]


def all_blocks():
    result = {}
    for gen in GENERATORS:
        lines = gen()
        name = lines[0].split()[-1]
        result[name] = lines
    assert set(result) == set(HOMES), "every generated block needs a home in HOMES: %s" % sorted(set(result) ^ set(HOMES))
    return result


def sanity():
    """Public reference vectors, so the transcription is checked against something it did not produce."""
    # SplitMix64 seeded 0: the sequence published with the generator (Vigna) and reproduced by every
    # implementation of it.
    s = Stream(0)
    expected = [0xE220A8397B1DCDAF, 0x6E789E6AA1B965F4, 0x06C45D188009454F, 0xF88BB8A8724C81EC,
                0x1B39896A51A8749B]
    got = [s.next_u64() for _ in expected]
    assert got == expected, [hex(v) for v in got]
    # FNV-1a 64: the test vectors from the FNV author's page.
    assert name_key("") == 0xCBF29CE484222325
    assert name_key("a") == 0xAF63DC4C8601EC8C
    assert name_key("foobar") == 0x85944171F73967E8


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
        print("%s: no block of this generator lives in this file (HOMES in tools/random_ref.py)" % path)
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
                print("%s: a golden block differs from tools/random_ref.py; regenerate with --write" % path)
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

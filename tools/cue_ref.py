#!/usr/bin/env python3
"""A transcription of src/core/PresentationRandom.cpp and of SoundCue::Resolve (src/core/SoundCue.cpp) in Python, and the source of the
golden blocks tests/test_feedback.cpp pins.

WHY IT EXISTS. A sound cue's variant is chosen by a stateless hash of the cue, a counter, a caller and an ordinal (S27), and the choice
must be the same on every platform and compiler: the same footstep on the replay of a recording, the same on the owner's two laptops.
The table in the test is therefore not recorded from the C++ (that would only say "this build agrees with itself"): it is produced
here, by the same integer operations written again in another language. Python integers are exact (every 64-bit step is masked), and
the two float steps (a range's lerp) are IEEE doubles rounded to float once, the way DetMath and tools/easing_ref.py do it. The
mixing itself is S8's, checked here against the first rows of tools/random_ref.py's own table of the same function.

The scenarios (a cue's weights and ranges, the history it runs through) are written ONCE here and again, in C++, in the test; a block
holds only the outputs, so a fixture that drifts between the two languages shows as a difference, not as a silent agreement.

USE.
    python3 tools/cue_ref.py                    print the golden blocks
    python3 tools/cue_ref.py --check FILE...    exit 1 unless each block inside FILE equals what is generated now (tools/check.sh docs)
    python3 tools/cue_ref.py --write FILE...    rewrite the blocks inside FILE in place

A block in a test file is the text between `// BEGIN GOLDEN <name>` and `// END GOLDEN <name>`. Never edit one by hand.
"""

import math
import os
import struct
import sys

MASK = (1 << 64) - 1
GAMMA = 0x9E3779B97F4A7C15
SHUFFLE_DOMAIN = 0x53485546464C45
UNIT = 1024
MAX_UNITS = 1 << 20


# ---- float32 --------------------------------------------------------------------------------------------------

def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bits32(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


# ---- S8's mixing (src/core/RandomService.cpp) ------------------------------------------------------------------

def mix64(value):
    value &= MASK
    value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & MASK
    value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & MASK
    return value ^ (value >> 31)


def hash64(key, counter):
    return mix64((key + counter * GAMMA) & MASK)


def unit_float(bits):
    top24 = ((bits >> 32) & 0xFFFFFFFF) >> 8
    return top24 * (1.0 / 16777216.0)   # exact: an integer below 2^24 times a power of two


def name_key(name):
    h = 0xcbf29ce484222325
    for c in name.encode("utf-8"):
        h ^= c
        h = (h * 0x100000001b3) & MASK
    return h


# ---- PresentationRandom ------------------------------------------------------------------------------------------

def key_of(cue_id, counter, caller, ordinal):
    k = hash64(cue_id, counter)
    k = hash64(k, caller)
    return hash64(k, ordinal)


def draw(key, index):
    return hash64(key, index)


def below(bits, total):
    return (((bits >> 32) * total) & MASK) >> 32


def lerp(lo, hi, bits):
    if not (hi > lo):
        return lo
    return f32(lo + (hi - lo) * unit_float(bits))


# ---- SoundCue ----------------------------------------------------------------------------------------------------

def weight_units(weight):
    w = f32(weight)
    if not (w > 0.0):
        return 0
    if math.isinf(w):
        return MAX_UNITS
    units = w * UNIT + 0.5
    if not (units < MAX_UNITS):
        return MAX_UNITS
    return int(math.floor(units))


class Cue:
    def __init__(self, path, mode, weights, volume=(1.0, 1.0), pitch=(1.0, 1.0)):
        self.id = name_key(path)
        self.mode = mode
        self.weights = weights
        self.volume = (f32(volume[0]), f32(volume[1]))
        self.pitch = (f32(pitch[0]), f32(pitch[1]))


class History:
    def __init__(self):
        self.plays = 0
        self.last = -1


def resolve(cue, history, counter, caller, ordinal):
    """Returns (clip, volume, pitch), or None when nothing plays (cooldown is not part of the goldens)."""
    count = len(cue.weights)
    units = [weight_units(w) for w in cue.weights]
    eligible = sum(1 for u in units if u > 0)
    if eligible == 0:
        return None
    key = key_of(cue.id, counter, caller, ordinal)
    if cue.mode == "Shuffle":
        bag = [i for i in range(count) if units[i] > 0]
        k = len(bag)
        base = hash64(cue.id, SHUFFLE_DOMAIN)
        if k == 1:
            pick = bag[0]
        elif k == 2:
            pick = bag[((base >> 32) + history.plays) & 1]
        else:
            def order_of(rnd):
                round_key = hash64(base, rnd)
                return sorted((hash64(round_key, i), i) for i in bag)
            rnd = history.plays // k
            slot = history.plays % k
            order = order_of(rnd)
            if rnd > 0:
                before = order_of(rnd - 1)
                if order[0][1] == before[k - 1][1]:
                    order[0], order[1] = order[1], order[0]
            pick = order[slot][1]
    else:
        if cue.mode == "NoRepeat" and eligible >= 2 and 0 <= history.last < count:
            units[history.last] = 0
        total = sum(units)
        target = below(draw(key, 0), total)
        cumulative = 0
        pick = -1
        for i in range(count):
            cumulative += units[i]
            if target < cumulative:
                pick = i
                break
    volume = lerp(cue.volume[0], cue.volume[1], draw(key, 1))
    pitch = lerp(cue.pitch[0], cue.pitch[1], draw(key, 2))
    history.plays += 1
    history.last = pick
    return pick, volume, pitch


# ---- the scenarios (mirrored in tests/test_feedback.cpp) ---------------------------------------------------------

CAPTION = "tests/cues/"

def scenario_random():
    return Cue(CAPTION + "random.cue", "Random", [1.0, 2.0, 0.5, 0.0, 1.0], (0.5, 1.0), (0.75, 1.25))


def scenario_norepeat():
    return Cue(CAPTION + "norepeat.cue", "NoRepeat", [1.0, 1.0, 2.0, 1.0])


def scenario_shuffle(n, weights):
    return Cue(CAPTION + "shuffle%d.cue" % n, "Shuffle", weights)


KEY_ROWS = [(0, 0, 0, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1),
            (0x0123456789ABCDEF, 4242, 0x00000000000000AB, 3), (MASK, MASK, MASK, MASK), (name_key("tests/cues/random.cue"), 100, 77, 0)]
UNIT_ROWS = [0.0, -1.0, 0.0004, 0.0005, 0.001, 0.5, 1.0, 1.5, 3.0, 1023.99, 1024.0, 5000.0, float("inf"), 1.0e-30]


# ---- the blocks --------------------------------------------------------------------------------------------------

def h64(v):
    return "0x%016XULL" % v


def h32(v):
    return "0x%08Xu" % v


def block(name, lines):
    return ["// BEGIN GOLDEN %s" % name] + lines + ["// END GOLDEN %s" % name]


def gen_cue():
    out = []
    out.append("struct CueKeyRow { uint64_t cueId, counter, caller, ordinal, key, draw0, draw1, draw2; };")
    out.append("constexpr CueKeyRow kCueKeys[] = {")
    for (c, n, k, o) in KEY_ROWS:
        key = key_of(c, n, k, o)
        out.append("    {%s, %s, %s, %s, %s, %s, %s, %s}," % (h64(c), h64(n), h64(k), h64(o), h64(key), h64(draw(key, 0)), h64(draw(key, 1)), h64(draw(key, 2))))
    out.append("};")
    out.append("constexpr uint64_t kCueNameKeyRandom = %s;" % h64(name_key(CAPTION + "random.cue")))

    out.append("struct CueUnitRow { uint32_t weightBits; uint32_t units; };")
    out.append("constexpr CueUnitRow kCueUnits[] = {")
    for w in UNIT_ROWS:
        wf = f32(w) if not math.isinf(w) else w
        b = struct.unpack("<I", struct.pack("<f", wf))[0]
        out.append("    {%s, %d}, // %r" % (h32(b), weight_units(wf), w))
    out.append("};")

    cue = scenario_random()
    hist = History()
    out.append("struct CueDrawRow { int clip; uint32_t volumeBits; uint32_t pitchBits; };")
    out.append("// Random: five clips of weight 1, 2, 0.5, 0, 1; counters 0 to 15, caller 0x1234, ordinal 0.")
    out.append("constexpr CueDrawRow kCueRandom[16] = {")
    for counter in range(16):
        clip, vol, pit = resolve(cue, hist, counter, 0x1234, 0)
        out.append("    {%d, %s, %s}," % (clip, h32(bits32(vol)), h32(bits32(pit))))
    out.append("};")

    cue = scenario_norepeat()
    hist = History()
    seq = [resolve(cue, hist, counter, 7, 0)[0] for counter in range(24)]
    out.append("// NoRepeat: four clips of weight 1, 1, 2, 1; counters 0 to 23, caller 7, ordinal 0.")
    out.append("constexpr int kCueNoRepeat[24] = {%s};" % ", ".join(str(c) for c in seq))

    for n, weights in ((4, [1.0, 0.0, 3.0, 1.0, 2.0]), (3, [1.0, 1.0, 1.0]), (2, [0.0, 5.0, 1.0]), (5, [1, 1, 1, 1, 1])):
        cue = scenario_shuffle(n, weights)
        hist = History()
        seq = [resolve(cue, hist, 0, 0, 0)[0] for _ in range(40)]
        out.append("// Shuffle with %d clips that can play (weights %s): the first forty plays." % (n, ", ".join("%g" % w for w in weights)))
        out.append("constexpr int kCueShuffle%d[40] = {%s};" % (n, ", ".join(str(c) for c in seq)))
    return block("cue", out)


HOMES = {"cue": "test_feedback.cpp"}
GENERATORS = [gen_cue]


def all_blocks():
    result = {}
    for gen in GENERATORS:
        lines = gen()
        result[lines[0].split()[-1]] = lines
    assert set(result) == set(HOMES), "every generated block needs a home in HOMES: %s" % sorted(set(result) ^ set(HOMES))
    return result


def sanity():
    """Facts this file did not produce."""
    # S8's mixing: the SplitMix64 finaliser of 0 is 0, and of 1 is the well-known value; Hash(key, 0) is Mix64(key).
    assert mix64(0) == 0
    assert mix64(1) == 0x5692161D100B05E5, hex(mix64(1))
    assert hash64(7, 0) == mix64(7)
    assert hash64(0, 1) == mix64(GAMMA)
    assert name_key("") == 0xcbf29ce484222325 and name_key("a") == 0xaf63dc4c8601ec8c, hex(name_key("a"))
    # The pick is a multiply-shift into [0, total).
    for total in (1, 2, 3, 1000, (1 << 28)):
        for bits in (0, MASK, 1 << 63, 0x123456789ABCDEF0):
            assert 0 <= below(bits, total) < total
    # The facts every mode promises, over every scenario below.
    for n, weights in ((3, [1, 1, 1]), (4, [1, 0, 3, 1, 2]), (5, [1] * 5), (2, [0, 5, 1])):
        cue = scenario_shuffle(n, weights)
        hist = History()
        seq = [resolve(cue, hist, 0, 0, 0)[0] for _ in range(120)]
        eligible = sorted(i for i, w in enumerate(weights) if w > 0)
        k = len(eligible)
        for r in range(len(seq) // k):
            assert sorted(seq[r * k:(r + 1) * k]) == eligible, (n, r, seq)
        assert all(a != b for a, b in zip(seq, seq[1:])) or k == 1, (n, seq)
    cue = scenario_norepeat()
    hist = History()
    seq = [resolve(cue, hist, c, 7, 0)[0] for c in range(200)]
    assert all(a != b for a, b in zip(seq, seq[1:])), seq
    cue = scenario_random()
    hist = History()
    counts = [0] * 5
    for c in range(4000):
        counts[resolve(cue, hist, c, 0x1234, 0)[0]] += 1
    assert counts[3] == 0 and counts[1] > counts[0] > counts[2] > 0, counts


def apply(path, blocks, write):
    """Returns (ok, changed). ok is False for a malformed block AND for a file whose set of blocks is not exactly the set HOMES gives it."""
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
        print("%s: no block of this generator lives in this file (HOMES in tools/cue_ref.py)" % path)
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
                print("%s: a golden block differs from tools/cue_ref.py; regenerate with --write" % path)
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

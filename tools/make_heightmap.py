#!/usr/bin/env python3
"""Writes heightmaps for the engine's terrain (S25): a deterministic hills map of any size as a 16-bit grayscale PNG, an 8-bit one and a raw
little-endian 16-bit file, and the three tiny fixtures tests/test_heightmap.cpp decodes. Standard library only.

WHY IT EXISTS. A heightmap is an asset, and the engine's decoder (src/core/HeightmapImage.cpp) has to be shown real files written by
something that shares no code with it, at sizes the cloud box cannot look at (1025 x 1025 and 2049 x 2049, which the local handoff
loads on the two laptops). Everything here is integer arithmetic and the PNG's deflate stream is STORED (uncompressed blocks), so the
bytes are the same on every machine and under every zlib; `--zlib` compresses instead, which is smaller and whose bytes depend on the
zlib that made them (the decoded samples do not).

USE.
    python3 tools/make_heightmap.py generate --size 1025 --out heightmap_out/hills1025
        writes heightmap_out/hills1025.png (16-bit), .r16 (raw little-endian) and, with --formats, any of png16, png8, raw16
        --depth D for a non-square map, --seed S (default 1), --zlib for a compressed PNG
    python3 tools/make_heightmap.py fixtures --check        exit 1 unless the committed fixtures are what this writes now
    python3 tools/make_heightmap.py fixtures --write        rewrite them (tests/fixtures/heightmap/)
    python3 tools/make_heightmap.py info FILE [WIDTH DEPTH] size, range and the engine's content hash of a PNG or raw file (a raw file needs its size)
    python3 tools/make_heightmap.py selftest                the tool's own controls (a gate that cannot fail is the failure this repository has shipped before)

The content hash is src/core/HeightmapImage.cpp's Heightmap::ContentHash: FNV-1a 64 over width, depth and maxSample (four little-endian
bytes each) and then every sample (two little-endian bytes).
"""

import os
import struct
import sys
import tempfile
import zlib

MASK64 = (1 << 64) - 1
FNV_OFFSET = 14695981039346656037
FNV_PRIME = 1099511628211

HERE = os.path.dirname(os.path.abspath(__file__))
FIXTURE_DIR = os.path.join(HERE, "..", "tests", "fixtures", "heightmap")


# ---- the engine's content hash -------------------------------------------------------------------------------------------

def content_hash(width, depth, max_sample, samples):
    h = FNV_OFFSET
    for value in (width, depth, max_sample):
        for i in range(4):
            h = ((h ^ ((value >> (8 * i)) & 0xFF)) * FNV_PRIME) & MASK64
    for s in samples:
        h = ((h ^ (s & 0xFF)) * FNV_PRIME) & MASK64
        h = ((h ^ (s >> 8)) * FNV_PRIME) & MASK64
    return h if h != 0 else 1


# ---- the samples ---------------------------------------------------------------------------------------------------------

def mix64(x):
    x &= MASK64
    x = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
    x = ((x ^ (x >> 27)) * 0x94D049BB133111EB) & MASK64
    return x ^ (x >> 31)


def lattice(seed, ix, iz, octave):
    """A 16-bit number for the lattice point (ix, iz) of one octave: integers only."""
    key = (seed * 0x9E3779B97F4A7C15 + (ix & MASK64) * 0xC2B2AE3D27D4EB4F + (iz & MASK64) * 0x165667B19E3779F9 + octave) & MASK64
    return mix64(key) >> 48


def smooth12(t):
    """3t^2 - 2t^3 for t in [0, 4096], in the same 12-bit fixed point."""
    return (t * t * (3 * 4096 - 2 * t)) >> 24


def value_noise(seed, x, z, cell, octave):
    ix, fx = divmod(x, cell)
    iz, fz = divmod(z, cell)
    tx = smooth12(fx * 4096 // cell)
    tz = smooth12(fz * 4096 // cell)
    a = lattice(seed, ix, iz, octave)
    b = lattice(seed, ix + 1, iz, octave)
    c = lattice(seed, ix, iz + 1, octave)
    d = lattice(seed, ix + 1, iz + 1, octave)
    top = a + (((b - a) * tx) >> 12)
    bottom = c + (((d - c) * tx) >> 12)
    return top + (((bottom - top) * tz) >> 12)


def hills(width, depth, seed):
    """Four octaves of value noise, lattice spacings 256, 128, 64 and 32 samples, weights 8, 4, 2, 1: row-major 16-bit samples."""
    octaves = [(256, 8), (128, 4), (64, 2), (32, 1)]
    samples = []
    for z in range(depth):
        for x in range(width):
            total = 0
            for index, (cell, weight) in enumerate(octaves):
                total += weight * value_noise(seed, x, z, cell, index)
            samples.append(total // 15)
    return samples


def ramp16_samples():
    """Fixture one: 8 x 6, a ramp along x with a small slope along z, 16 bits: every byte of a sample is exercised."""
    return 8, 6, [x * 7000 + z * 300 for z in range(6) for x in range(8)]


def steps8_samples():
    """Fixture two: 6 x 4, an 8-bit picture whose columns step through 0, 51, 102, 153, 204, 255 (a fifth of white each)."""
    return 6, 4, [x * 51 for z in range(4) for x in range(6)]


FIXTURES = {
    "ramp16.png": ("png", 16, ramp16_samples),
    "steps8.png": ("png", 8, steps8_samples),
    "ramp16.r16": ("raw", 16, ramp16_samples),
}


# ---- PNG and raw writers -------------------------------------------------------------------------------------------------

def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def stored_zlib(raw):
    """A zlib stream of stored (uncompressed) blocks: the same bytes under every zlib."""
    out = bytearray(b"\x78\x01")
    pos = 0
    while True:
        part = raw[pos:pos + 65535]
        pos += len(part)
        final = pos >= len(raw)
        out += struct.pack("<BHH", 1 if final else 0, len(part), len(part) ^ 0xFFFF) + part
        if final:
            break
    out += struct.pack(">I", zlib.adler32(raw) & 0xFFFFFFFF)
    return bytes(out)


def png_gray(width, depth, samples, bit_depth, compress=False):
    assert bit_depth in (8, 16) and len(samples) == width * depth
    rows = bytearray()
    for z in range(depth):
        rows.append(0)
        row = samples[z * width:(z + 1) * width]
        rows += struct.pack(">%dH" % width, *row) if bit_depth == 16 else bytes(row)
    raw = bytes(rows)
    idat = zlib.compress(raw, 9) if compress else stored_zlib(raw)
    ihdr = struct.pack(">IIBBBBB", width, depth, bit_depth, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def raw16(samples):
    return struct.pack("<%dH" % len(samples), *samples)


# ---- an independent reader, for the selftest and `info` ------------------------------------------------------------------------

def read_png_gray(data):
    """(width, depth, bit_depth, samples) of a grayscale PNG with filter 0 on every row (this tool's own output)."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos = 8
    idat = b""
    header = None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        (crc,) = struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])
        assert crc == zlib.crc32(kind + body) & 0xFFFFFFFF, "bad crc in " + kind.decode()
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    width, depth, bit_depth, color, _, _, _ = header
    assert color == 0, "not grayscale"
    raw = zlib.decompress(idat)
    bytes_per_sample = bit_depth // 8
    stride = 1 + width * bytes_per_sample
    assert len(raw) == stride * depth
    samples = []
    for z in range(depth):
        row = raw[z * stride:(z + 1) * stride]
        assert row[0] == 0, "this reader handles filter 0 only"
        if bit_depth == 16:
            samples += list(struct.unpack(">%dH" % width, row[1:]))
        else:
            samples += list(row[1:])
    return width, depth, bit_depth, samples


def read_raw16(data, width, depth):
    assert len(data) == 2 * width * depth, "the file is %d bytes, not %d" % (len(data), 2 * width * depth)
    return list(struct.unpack("<%dH" % (width * depth), data))


# ---- commands ------------------------------------------------------------------------------------------------------------

def fixture_bytes(name):
    kind, bits, make = FIXTURES[name]
    width, depth, samples = make()
    return png_gray(width, depth, samples, bits) if kind == "png" else raw16(samples)


def cmd_fixtures(argv):
    write = "--write" in argv
    if not write and "--check" not in argv:
        print("fixtures needs --check or --write")
        return 2
    ok = True
    os.makedirs(FIXTURE_DIR, exist_ok=True)
    for name in FIXTURES:
        path = os.path.join(FIXTURE_DIR, name)
        fresh = fixture_bytes(name)
        have = open(path, "rb").read() if os.path.exists(path) else None
        if have == fresh:
            continue
        if write:
            open(path, "wb").write(fresh)
            print("%s: written (%d bytes)" % (name, len(fresh)))
        else:
            print("%s: %s; regenerate with: python3 tools/make_heightmap.py fixtures --write" % (name, "missing" if have is None else "differs from what this writes"))
            ok = False
    return 0 if ok else 1


def cmd_generate(argv):
    options = {"--size": None, "--depth": None, "--seed": "1", "--out": None, "--formats": "png16,raw16"}
    flags = set()
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--zlib":
            flags.add(a)
        elif a in options:
            i += 1
            if i >= len(argv):
                print("%s needs a value" % a)
                return 2
            options[a] = argv[i]
        else:
            print("unknown argument %s" % a)
            return 2
        i += 1
    if options["--size"] is None or options["--out"] is None:
        print("generate needs --size N and --out PREFIX")
        return 2
    width = int(options["--size"])
    depth = int(options["--depth"]) if options["--depth"] else width
    seed = int(options["--seed"])
    if width < 2 or depth < 2 or width > 32768 or depth > 32768 or width * depth > (1 << 26):
        print("the engine reads sizes from 2 x 2 up to 32768 a side and 2^26 cells: %d x %d is outside" % (width, depth))
        return 2
    prefix = options["--out"]
    folder = os.path.dirname(prefix)
    if folder:
        os.makedirs(folder, exist_ok=True)
    samples = hills(width, depth, seed)
    for fmt in options["--formats"].split(","):
        if fmt == "png16":
            path, data = prefix + ".png", png_gray(width, depth, samples, 16, "--zlib" in flags)
        elif fmt == "png8":
            path, data = prefix + "_8.png", png_gray(width, depth, [s >> 8 for s in samples], 8, "--zlib" in flags)
        elif fmt == "raw16":
            path, data = prefix + ".r16", raw16(samples)
        else:
            print("unknown format %s (png16, png8, raw16)" % fmt)
            return 2
        open(path, "wb").write(data)
        print("%s: %d x %d, %d bytes" % (path, width, depth, len(data)))
    print("content hash (16-bit) %016x, range %d to %d" % (content_hash(width, depth, 65535, samples), min(samples), max(samples)))
    return 0


def cmd_info(argv):
    if not argv:
        print("info needs a file")
        return 2
    path = argv[0]
    data = open(path, "rb").read()
    if path.lower().endswith(".png"):
        width, depth, bits, samples = read_png_gray(data)
        max_sample = 65535 if bits == 16 else 255
    else:
        if len(argv) < 3:
            print("a raw file needs its WIDTH DEPTH")
            return 2
        width, depth = int(argv[1]), int(argv[2])
        samples = read_raw16(data, width, depth)
        max_sample = 65535
    print("%s: %d x %d, white %d, range %d to %d, content hash %016x" % (path, width, depth, max_sample, min(samples), max(samples),
                                                                       content_hash(width, depth, max_sample, samples)))
    return 0


def expect(condition, what):
    if not condition:
        raise AssertionError(what)


def cmd_selftest(argv):
    # the public FNV-1a vector, through the hash's byte loop: width=0, depth=0, maxSample=0 of an empty image folds twelve zero bytes
    h = FNV_OFFSET
    for _ in range(12):
        h = ((h ^ 0) * FNV_PRIME) & MASK64
    expect(content_hash(0, 0, 0, []) == h, "the hash of an empty image is the fold of twelve zero bytes")

    # byte order: 0x1234 is 34 12 in the raw file and 12 34 in the PNG
    expect(raw16([0x1234]) == b"\x34\x12", "raw is little-endian")
    w, d, bits, back = read_png_gray(png_gray(1, 1, [0x1234], 16))
    expect((w, d, bits, back) == (1, 1, 16, [0x1234]), "a 16-bit PNG reads back")

    # the fixtures: the committed files are what this writes, and read back as the formulas
    expect(cmd_fixtures(["--check"]) == 0, "the committed fixtures are what this writes")
    for name, (kind, bits, make) in FIXTURES.items():
        width, depth, samples = make()
        data = open(os.path.join(FIXTURE_DIR, name), "rb").read()
        if kind == "png":
            expect(read_png_gray(data) == (width, depth, bits, samples), name + " reads back as its formula")
        else:
            expect(read_raw16(data, width, depth) == samples, name + " reads back as its formula")
    w, d, s = ramp16_samples()
    expect(read_png_gray(fixture_bytes("ramp16.png"))[3] == read_raw16(fixture_bytes("ramp16.r16"), w, d), "the PNG and the raw fixture are the same numbers")

    # the generator: deterministic, in range, a different seed is a different map, the sizes it makes are the sizes it says
    a = hills(33, 17, 1)
    expect(a == hills(33, 17, 1), "the same seed is the same map")
    expect(a != hills(33, 17, 2), "another seed is another map")
    expect(len(a) == 33 * 17 and 0 <= min(a) and max(a) <= 65535, "33 x 17 samples within 16 bits")
    expect(len(set(a)) > 100, "a map has relief")
    expect(content_hash(33, 17, 65535, a) == PINNED_HILLS_33_17, "the hills of seed 1 at 33 x 17 are the pinned numbers (%016x)" % content_hash(33, 17, 65535, a))

    # the three formats of one map agree, and compression changes bytes and not samples
    with tempfile.TemporaryDirectory() as folder:
        prefix = os.path.join(folder, "m")
        expect(cmd_generate(["--size", "40", "--depth", "24", "--out", prefix, "--formats", "png16,png8,raw16"]) == 0, "generate runs")
        samples = hills(40, 24, 1)
        expect(read_png_gray(open(prefix + ".png", "rb").read()) == (40, 24, 16, samples), "the 16-bit PNG holds the samples")
        expect(read_png_gray(open(prefix + "_8.png", "rb").read()) == (40, 24, 8, [s >> 8 for s in samples]), "the 8-bit PNG holds their high bytes")
        expect(read_raw16(open(prefix + ".r16", "rb").read(), 40, 24) == samples, "the raw file holds them")
        expect(cmd_generate(["--size", "40", "--depth", "24", "--out", prefix + "z", "--formats", "png16", "--zlib"]) == 0, "generate --zlib runs")
        expect(read_png_gray(open(prefix + "z.png", "rb").read())[3] == samples, "a compressed PNG holds the same samples")

    # controls: a flipped byte in a PNG is seen by the reader's checksums, a missing size is refused, a size over the engine's limit is refused
    bad = bytearray(fixture_bytes("ramp16.png"))
    bad[-20] ^= 0x01
    caught = False
    try:
        read_png_gray(bytes(bad))
    except (AssertionError, zlib.error):
        caught = True
    expect(caught, "a flipped byte must be seen by the reader")
    expect(cmd_generate(["--out", "x"]) == 2, "no size is refused")
    expect(cmd_generate(["--size", "40000", "--out", "x"]) == 2, "a size past the engine's limit is refused")
    print("make_heightmap selftest: every control held.")
    return 0


# 33 x 17, seed 1: recorded from this file when it was written; it exists so that an edit to the generator is a decision.
PINNED_HILLS_33_17 = 0x7528a6397f97c4fe


def main(argv):
    if len(argv) < 2 or argv[1] not in ("generate", "fixtures", "info", "selftest"):
        print(__doc__)
        return 2
    return {"generate": cmd_generate, "fixtures": cmd_fixtures, "info": cmd_info, "selftest": cmd_selftest}[argv[1]](argv[2:])


if __name__ == "__main__":
    sys.exit(main(sys.argv))

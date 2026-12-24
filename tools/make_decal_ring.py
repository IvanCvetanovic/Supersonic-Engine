#!/usr/bin/env python3
"""Writes tests/fixtures/decal_ring.png, the ring of the decal_ground fixture: a 128 x 128 RGBA picture, opaque between
two radii and transparent elsewhere. Stdlib only; the same bytes on every machine (stored deflate, no compression).

    python3 tools/make_decal_ring.py [path]
"""
import struct
import sys
import zlib

SIZE = 128
INNER = 40.0
OUTER = 58.0
COLOUR = (255, 190, 30, 235)


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def main(path):
    rows = bytearray()
    for y in range(SIZE):
        rows.append(0)
        for x in range(SIZE):
            dx = x + 0.5 - SIZE / 2.0
            dy = y + 0.5 - SIZE / 2.0
            d2 = dx * dx + dy * dy
            rows.extend(COLOUR if INNER * INNER <= d2 <= OUTER * OUTER else (0, 0, 0, 0))
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 0)) + chunk(b"IEND", b"")
    with open(path, "wb") as out:
        out.write(png)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "tests/fixtures/decal_ring.png")

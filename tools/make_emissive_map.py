#!/usr/bin/env python3
"""Writes tests/fixtures/emissive_windows.png, the emissive map of the emissive_map fixture: a 64 x 64 RGBA picture, black
with a grid of lit windows of four colours (white, warm, cyan and magenta) in two sizes of their own, one of them dark.
Stdlib only; the same bytes on every machine (stored deflate, no compression).

    python3 tools/make_emissive_map.py [path]
"""
import struct
import sys
import zlib

SIZE = 64
WHITE = (255, 255, 255, 255)
WARM = (255, 170, 60, 255)
CYAN = (60, 220, 255, 255)
MAGENTA = (255, 80, 200, 255)
DARK = (0, 0, 0, 255)
# Three columns and three rows of windows, the colour of each; DARK is one that is not lit.
WINDOWS = ((WHITE, WARM, CYAN), (CYAN, DARK, WHITE), (WARM, MAGENTA, WARM))


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def main(path):
    rows = bytearray()
    for y in range(SIZE):
        rows.append(0)
        for x in range(SIZE):
            colour = DARK
            # Windows of 12 x 14 texels with a black frame of 7 between them, inside a 4 texel margin.
            cx, cy = x - 4, y - 4
            if 0 <= cx < 56 and 0 <= cy < 56 and cx % 20 < 12 and cy % 20 < 14:
                colour = WINDOWS[cy // 20][cx // 20]
            rows.extend(colour)
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 0)) + chunk(b"IEND", b"")
    with open(path, "wb") as out:
        out.write(png)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "tests/fixtures/emissive_windows.png")

#!/usr/bin/env python3
"""Writes the five 32x32 button-skin pictures beside this file (S14's fixture menu, tests/fixtures/ui/ui_widgets.scene).

Plain RGBA PNGs from the standard library (zlib), a rounded-looking frame eight pixels wide round a flat centre, so a nine-slice with a border of 8 stretches
the centre and keeps the frame. Deterministic: the same bytes on every run. They are fixtures for a person's eyes (does a skin per state show, does the focused
picture show while the ring is on the button), not test oracles, and nothing in a suite reads their pixels.
"""
import os
import struct
import sys
import zlib

SIZE = 32
BORDER = 8


def png(path, frame, centre):
    rows = []
    for y in range(SIZE):
        row = bytearray([0])  # filter type: none
        for x in range(SIZE):
            edge = min(x, y, SIZE - 1 - x, SIZE - 1 - y)
            # the four corners are cut off so the skin reads as rounded
            corner = min(x, SIZE - 1 - x) < 3 and min(y, SIZE - 1 - y) < 3 and (min(x, SIZE - 1 - x) + min(y, SIZE - 1 - y)) < 2
            if corner:
                row += bytes((0, 0, 0, 0))
            elif edge < BORDER // 2:
                row += bytes(frame)
            else:
                row += bytes(centre)
        rows.append(bytes(row))
    raw = b"".join(rows)

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    blob = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as handle:
        handle.write(blob)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    png(os.path.join(here, "normal.png"), (150, 170, 220, 255), (40, 60, 120, 255))
    png(os.path.join(here, "hover.png"), (200, 215, 250, 255), (60, 90, 170, 255))
    png(os.path.join(here, "pressed.png"), (110, 125, 170, 255), (25, 40, 85, 255))
    png(os.path.join(here, "disabled.png"), (110, 110, 110, 255), (60, 60, 60, 255))
    png(os.path.join(here, "focused.png"), (255, 220, 90, 255), (55, 75, 140, 255))
    return 0


if __name__ == "__main__":
    sys.exit(main())

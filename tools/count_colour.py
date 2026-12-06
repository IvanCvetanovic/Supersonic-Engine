#!/usr/bin/env python3
"""Counts the pixels of a PNG that are near a colour: a number a picture check can put a floor or a ceiling under.

    tools/count_colour.py <png> --colour R,G,B [--tolerance N] [--region X0,Y0,X1,Y1] [--min N] [--max N]
    tools/count_colour.py --selftest

A pixel counts when each of its R, G and B is within `--tolerance` (default 0: the exact colour) of the one asked for; `--region` is the
half-open rectangle [X0, X1) x [Y0, Y1) in pixels, the whole picture by default. The one line it prints is `count <N>`. Exit status: 0 the count
is inside [--min, --max] (no bounds: always), 1 it is not, 2 the PNG could not be read or the arguments are wrong.

WHAT IT IS FOR (card S22b). The editor's collider tool draws its outline in Brand::Good (109,206,118) for a solid collider and Brand::Warn
(242,196,79) for a trigger, over the picture and through ImGui, so that "the tool drew an outline" is a count of those colours in the window's
picture (`--screenshot-ui`) rather than somebody's memory of having looked. The control is the same scene with the transform gizmo as the tool,
which draws neither colour: a count near zero. Both are in docs/planning/2026-12-06-s22b-local-handoff.md, with the counts the cloud measured.
It reads 8-bit RGB or RGBA PNGs without interlace, through the decoder tools/fixtures.py uses for the same files (standard library only).
"""
import argparse
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fixtures  # noqa: E402  (the PNG decoder and encoder; importing it runs nothing)


def parse_triple(text, what):
    parts = text.split(",")
    if len(parts) != 3:
        raise ValueError("%s wants R,G,B" % what)
    values = [int(p) for p in parts]
    if any(v < 0 or v > 255 for v in values):
        raise ValueError("%s: each of R, G and B is 0 to 255" % what)
    return values


def count(width, height, rows, colour, tolerance, region):
    x0, y0, x1, y1 = region if region else (0, 0, width, height)
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(width, x1), min(height, y1)
    red, green, blue = colour
    found = 0
    for y in range(y0, y1):
        row = rows[y]
        for x in range(x0, x1):
            i = 4 * x
            if abs(row[i] - red) <= tolerance and abs(row[i + 1] - green) <= tolerance and abs(row[i + 2] - blue) <= tolerance:
                found += 1
    return found


def selftest():
    """Its own controls: a gate that cannot fail proves nothing."""
    width, height = 10, 6
    rows = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            if y < 2 and x < 3:
                row += bytes((109, 206, 118, 255))      # six pixels of exactly the colour
            elif y == 5 and x == 9:
                row += bytes((112, 200, 120, 255))      # one near it (3, 6 and 2 away)
            else:
                row += bytes((20, 20, 20, 255))
        rows.append(row)
    good = (109, 206, 118)
    checks = [
        ("exact colour counts the six", count(width, height, rows, good, 0, None) == 6),
        ("tolerance 6 takes the near one too", count(width, height, rows, good, 6, None) == 7),
        ("tolerance 5 does not (its green is 6 away)", count(width, height, rows, good, 5, None) == 6),
        ("a region that holds three of them", count(width, height, rows, good, 0, (0, 0, 3, 1)) == 3),
        ("a region that holds none", count(width, height, rows, good, 0, (3, 0, 10, 6)) == 0),
        ("a colour that is not there is zero", count(width, height, rows, (242, 196, 79), 0, None) == 0),
        ("a region past the picture is clipped, not an error", count(width, height, rows, good, 0, (-5, -5, 99, 99)) == 6),
    ]
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "probe.png")
        with open(path, "wb") as handle:
            handle.write(fixtures.encode_png(width, height, rows))
        read_width, read_height, read_rows = fixtures.decode_png(open(path, "rb").read())
        checks.append(("a written PNG reads back to the same count", (read_width, read_height) == (width, height) and count(read_width, read_height, read_rows, good, 0, None) == 6))
        run = lambda *args: main([path] + list(args))
        checks.append(("--min at the count passes", run("--colour", "109,206,118", "--min", "6") == 0))
        checks.append(("--min above the count FAILS", run("--colour", "109,206,118", "--min", "7") == 1))
        checks.append(("--max below the count FAILS", run("--colour", "109,206,118", "--max", "5") == 1))
        checks.append(("--max at the count passes", run("--colour", "109,206,118", "--max", "6") == 0))
        checks.append(("a colour that is not a triple is refused", run("--colour", "1,2") == 2))
        checks.append(("a file that is not a PNG is refused", main([__file__, "--colour", "1,2,3"]) == 2))
    failed = [name for name, ok in checks if not ok]
    for name, ok in checks:
        print("  %s: %s" % ("held" if ok else "FAILED", name))
    print("count_colour selftest: %d of %d held" % (len(checks) - len(failed), len(checks)))
    return 1 if failed else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("png", nargs="?")
    parser.add_argument("--colour", "--color", dest="colour")
    parser.add_argument("--tolerance", type=int, default=0)
    parser.add_argument("--region")
    parser.add_argument("--min", type=int, dest="minimum")
    parser.add_argument("--max", type=int, dest="maximum")
    parser.add_argument("--selftest", action="store_true")
    try:
        args = parser.parse_args(argv)
    except SystemExit as error:
        return 2 if error.code not in (0, None) else 0
    if args.selftest:
        return selftest()
    if args.png is None or args.colour is None:
        print("count_colour: a PNG and --colour R,G,B are required", file=sys.stderr)
        return 2
    try:
        colour = parse_triple(args.colour, "--colour")
        region = None
        if args.region:
            parts = [int(p) for p in args.region.split(",")]
            if len(parts) != 4:
                raise ValueError("--region wants X0,Y0,X1,Y1")
            region = tuple(parts)
        width, height, rows = fixtures.decode_png(open(args.png, "rb").read())
    except (ValueError, OSError, fixtures.ToolError, struct.error) as error:
        print("count_colour: %s" % error, file=sys.stderr)
        return 2
    found = count(width, height, rows, colour, args.tolerance, region)
    print("count %d" % found)
    if args.minimum is not None and found < args.minimum:
        print("count_colour: %d is under the least asked for (%d)" % (found, args.minimum), file=sys.stderr)
        return 1
    if args.maximum is not None and found > args.maximum:
        print("count_colour: %d is over the most asked for (%d)" % (found, args.maximum), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

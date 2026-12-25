#!/usr/bin/env python3
"""Writes the textures of the ground_soils fixture into tests/fixtures: the weight map soil_weights.png (64 x 64 RGBA, the
shares of grass, dirt, sand and rock in red, green, blue and alpha: grass everywhere, a winding dirt path, a patch of sand
and a patch of rock, soft at the edges) and the four soils soil_grass.png, soil_dirt.png, soil_sand.png and soil_rock.png
(16 x 16 speckle). Stdlib only, no transcendental function and no random module; the same bytes on every machine (stored
deflate, no compression).

    python3 tools/make_soil_maps.py [directory]
"""
import os
import struct
import sys
import zlib

WEIGHTS = 64
SOIL = 16
# The soils: file name, base colour, how far a texel strays from it, and the seed of its speckle.
SOILS = (("soil_grass.png", (70, 120, 40), 22, 1),
         ("soil_dirt.png", (124, 86, 52), 16, 2),
         ("soil_sand.png", (198, 172, 112), 12, 3),
         ("soil_rock.png", (114, 114, 120), 18, 4))


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def write_png(path, size, texels):
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            rows.extend(texels(x, y))
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 0)) + chunk(b"IEND", b"")
    with open(path, "wb") as out:
        out.write(png)


def speckle(x, y, seed):
    """A number in [-1, 1] from the texel and the soil: an integer hash, so neighbours do not stripe."""
    value = (x * 374761393 + y * 668265263 + seed * 2246822519) & 0xFFFFFFFF
    value = ((value ^ (value >> 13)) * 1274126177) & 0xFFFFFFFF
    value ^= value >> 16
    return (value & 0xFFFF) / 32767.5 - 1.0


def soil_texel(base, spread, seed):
    def texel(x, y):
        stray = speckle(x, y, seed) * spread
        # Rock keeps a dark crack along one diagonal, so a soil's repeat shows.
        if seed == 4 and (x + 2 * y) % SOIL == 0:
            stray = -2.5 * spread
        return tuple(min(255, max(0, int(round(c + stray)))) for c in base) + (255,)
    return texel


def soft(inner, outer, distance):
    """1 within `inner`, 0 beyond `outer`, smooth between."""
    t = min(1.0, max(0.0, (outer - distance) / (outer - inner)))
    return t * t * (3.0 - 2.0 * t)


def distance(u, v, cu, cv):
    return ((u - cu) ** 2 + (v - cv) ** 2) ** 0.5


def weight_texel(x, y):
    u = (x + 0.5) / WEIGHTS
    v = (y + 0.5) / WEIGHTS
    # The path's middle swings from side to side as it comes near: a smoothed triangle wave of v.
    phase = (v * 1.5) % 1.0
    wave = 1.0 - abs(2.0 * phase - 1.0)
    middle = 0.38 + 0.24 * wave * wave * (3.0 - 2.0 * wave)
    dirt = soft(0.045, 0.11, abs(u - middle))
    sand = soft(0.11, 0.24, distance(u, v, 0.82, 0.62)) * (1.0 - dirt)
    rock = soft(0.09, 0.2, distance(u, v, 0.2, 0.7)) * (1.0 - dirt)
    grass = max(0.0, 1.0 - dirt - sand - rock)
    return tuple(int(round(255 * share)) for share in (grass, dirt, sand, rock))


def main(directory):
    write_png(os.path.join(directory, "soil_weights.png"), WEIGHTS, weight_texel)
    for name, base, spread, seed in SOILS:
        write_png(os.path.join(directory, name), SOIL, soil_texel(base, spread, seed))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "tests/fixtures")

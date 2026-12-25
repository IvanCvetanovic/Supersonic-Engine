#!/usr/bin/env python3
"""The sample pictures and sounds of the weapon effects kit (HP9), made from nothing so that no file of anyone's is in the repository.

    python3 tools/make_weapon_assets.py            writes assets/textures/weapons/*.png and assets/audio/weapons/*.wav

Standard library only. The files are committed; this is how to make them again (and how to change them). The .meta files beside them are the engine's
(`SupersonicEngine --import-assets`), not this script's.
"""
import math
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def png(path, width, height, pixel):
    """pixel(x, y) -> (r, g, b, a), 0..255."""
    rows = b"".join(b"\x00" + bytes(c for x in range(width) for c in pixel(x, y)) for y in range(height))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    body = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(body)


def byte(v):
    return max(0, min(255, int(round(v * 255.0))))


def smooth(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


class Noise:
    """A fixed linear congruential stream, so the files are the same every time."""

    def __init__(self, seed):
        self.state = seed & 0xFFFFFFFF

    def next(self):
        self.state = (self.state * 1664525 + 1013904223) & 0xFFFFFFFF
        return (self.state >> 8) / float(0xFFFFFF) * 2.0 - 1.0


def flash_frame(u, v, cell):
    """One cell of the flash: a star that grows and thins over the four cells. u, v in -1..1."""
    r = math.hypot(u, v)
    a = math.atan2(v, u)
    spikes = (4, 6, 5, 7)[cell]
    reach = (0.55, 0.85, 0.95, 1.0)[cell]
    core = (0.45, 0.35, 0.22, 0.12)[cell]
    star = reach * (0.35 + 0.65 * abs(math.cos(a * spikes * 0.5 + cell)) ** 4)
    alpha = max(1.0 - smooth(core * 0.3, core, r), (1.0 - smooth(star * 0.4, star, r)) * (1.0 - 0.18 * cell))
    warm = smooth(0.0, reach, r)
    return (255, byte(1.0 - 0.35 * warm), byte(0.85 - 0.6 * warm), byte(alpha))


def flash_pixel(x, y):
    cell = (y // 32) * 2 + (x // 32)
    u = ((x % 32) + 0.5) / 16.0 - 1.0
    v = ((y % 32) + 0.5) / 16.0 - 1.0
    return flash_frame(u, v, cell)


def puff_pixel(x, y):
    u = (x + 0.5) / 16.0 - 1.0
    v = (y + 0.5) / 16.0 - 1.0
    r = math.hypot(u, v)
    lumps = 0.12 * math.sin(7.0 * u) * math.cos(9.0 * v)
    alpha = (1.0 - smooth(0.35, 1.0, r + lumps)) * 0.9
    return (255, 255, 255, byte(alpha))


def beam_pixel(x, y):
    """u is along the beam (0 the tail, 1 the head), v across it."""
    u = (x + 0.5) / 64.0
    v = (y + 0.5) / 8.0 * 2.0 - 1.0
    along = u * u * (1.0 - smooth(0.95, 1.0, u)) + smooth(0.95, 1.0, u) * 0.85
    across = max(0.0, 1.0 - v * v)
    return (255, 255, 255, byte(along * across))


def wav(path, samples, rate=22050):
    data = b"".join(struct.pack("<h", max(-32767, min(32767, int(round(s * 32767.0))))) for s in samples)
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(data))
    with open(path, "wb") as f:
        f.write(header + data)


def burst(seed, seconds, decay, tone, noise_mix, rate=22050):
    noise = Noise(seed)
    out = []
    last = 0.0
    for i in range(int(seconds * rate)):
        t = i / float(rate)
        n = noise.next()
        last = last + 0.45 * (n - last)
        envelope = math.exp(-t * decay) * min(1.0, i / 40.0)
        out.append(envelope * (noise_mix * last + (1.0 - noise_mix) * math.sin(2.0 * math.pi * tone * t)) * 0.8)
    return out


def main():
    textures = os.path.join(ROOT, "assets", "textures", "weapons")
    sounds = os.path.join(ROOT, "assets", "audio", "weapons")
    os.makedirs(textures, exist_ok=True)
    os.makedirs(sounds, exist_ok=True)
    png(os.path.join(textures, "flash_atlas.png"), 64, 64, flash_pixel)
    png(os.path.join(textures, "puff.png"), 32, 32, puff_pixel)
    png(os.path.join(textures, "beam.png"), 64, 8, beam_pixel)
    wav(os.path.join(sounds, "ping.wav"), burst(1, 0.18, 26.0, 2100.0, 0.15))
    wav(os.path.join(sounds, "thud.wav"), burst(2, 0.22, 18.0, 95.0, 0.55))
    wav(os.path.join(sounds, "chip.wav"), burst(3, 0.12, 40.0, 700.0, 0.8))
    return 0


if __name__ == "__main__":
    sys.exit(main())

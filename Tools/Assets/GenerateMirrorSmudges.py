# Copyright (c) 2026 DIVIDE-Studio
"""Writes the roughness map of the smudged mirror in the TestReflections scene.

The map goes to Assets/MiscImages/mirror_smudges.png: near-black clean glass, a wiped haze, fingerprints and a breath mark.
It is greybox content for validating rough planar reflections, not final art. See
Docs/Decisions/0038-screen-rect-fitted-planar-reflections.md.

Usage: python Tools/Assets/GenerateMirrorSmudges.py
Uses the Python standard library alone.
"""
import math
import random
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TARGET = ROOT / "Assets" / "MiscImages" / "mirror_smudges.png"

SIZE = 512
SEED = 7
CLEAN_ROUGHNESS = 0.03
# Greasy marks blur the reflection. Much rougher ones would average the whole mirror into one colour.
MAX_ROUGHNESS = 0.17


def write_grey_png(path, size, values):
    """values: size * size roughness values in [0, 1], top row first."""
    raw = bytearray()
    for row in range(size):
        raw.append(0)
        for value in values[row * size:(row + 1) * size]:
            byte = max(0, min(255, int(round(value * 255.0))))
            raw += bytes((byte, byte, byte, 255))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def smoothstep(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def fingerprint(x, y, centre_x, centre_y, angle, radius):
    """An oval of fine ridges, 1 at its centre."""
    dx, dy = x - centre_x, y - centre_y
    along = dx * math.cos(angle) + dy * math.sin(angle)
    across = -dx * math.sin(angle) + dy * math.cos(angle)
    distance = math.hypot(along / 1.4, across) / radius
    if distance >= 1.0:
        return 0.0
    ridges = 0.75 + 0.25 * math.sin(distance * 34.0 + 3.0 * math.sin(math.atan2(across, along)))
    return (1.0 - smoothstep(0.7, 1.0, distance)) * ridges


def main():
    rng = random.Random(SEED)
    prints = []
    for hand_x, hand_y, tilt in ((0.30, 0.34, -0.3), (0.72, 0.60, 0.4)):
        for finger in range(4):
            spread = (finger - 1.5) * 0.085
            prints.append((hand_x + spread, hand_y - 0.03 * math.cos(spread * 9.0) + rng.uniform(-0.01, 0.01), math.pi / 2 + tilt + spread, 0.026))
    streaks = [(rng.uniform(0.30, 0.95), rng.uniform(0.006, 0.02), rng.uniform(0.3, 1.0)) for _ in range(26)]

    values = []
    for row in range(SIZE):
        y = (row + 0.5) / SIZE
        for column in range(SIZE):
            x = (column + 0.5) / SIZE
            # A cloth wiped arcs around a point below the lower left corner
            arc = math.hypot(x + 0.15, y - 1.2)
            wipe = max(strength * max(0.0, 1.0 - abs(arc - radius) / width) for radius, width, strength in streaks)
            wipe *= smoothstep(0.35, 0.6, y) * 0.45
            breath = (1.0 - smoothstep(0.08, 0.2, math.hypot(x - 0.68, (y - 0.24) * 0.9))) * 0.85
            touch = max(fingerprint(x, y, *entry) for entry in prints) * 0.8
            smudge = max(wipe, breath, touch)
            values.append(CLEAN_ROUGHNESS + (MAX_ROUGHNESS - CLEAN_ROUGHNESS) * smudge)
    write_grey_png(TARGET, SIZE, values)


if __name__ == "__main__":
    main()

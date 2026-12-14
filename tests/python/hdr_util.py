# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Helpers for the environment image tests: PFM files, pbrt's equal-area
mapping and a decoder for the Radiance .hdr bytes the package resolver serves."""

import math
import struct


def square_to_sphere(px, py):
    """pbrt-v4's EqualAreaSquareToSphere."""
    u, v = 2 * px - 1, 2 * py - 1
    up, vp = abs(u), abs(v)
    signed_distance = 1 - (up + vp)
    r = 1 - abs(signed_distance)
    phi = (1 if r == 0 else (vp - up) / r + 1) * math.pi / 4
    z = math.copysign(1 - r * r, signed_distance)
    cos_phi = math.copysign(math.cos(phi), u)
    sin_phi = math.copysign(math.sin(phi), v)
    s = r * math.sqrt(max(0.0, 2 - r * r))
    return (cos_phi * s, sin_phi * s, z)


def normalize(v):
    n = math.sqrt(sum(c * c for c in v))
    return tuple(c / n for c in v)


def lobe_map(n, axis, power=30, floor=0.05):
    """An n x n equal-area map (rows from the top, rgb tuples) with a lobe
    around `axis` in the light's frame."""
    axis = normalize(axis)
    rows = []
    for y in range(n):
        row = []
        for x in range(n):
            d = square_to_sphere((x + 0.5) / n, (y + 0.5) / n)
            v = floor + max(0.0, sum(a * b for a, b in zip(d, axis))) ** power
            row.append((v, v * 0.5, v * 0.25))
        rows.append(row)
    return rows


def write_pfm(path, rows, scale=-1.0):
    """Writes rgb rows (top row first) as a PFM file; a negative scale is
    little-endian."""
    h, w = len(rows), len(rows[0])
    with open(path, "wb") as f:
        f.write(("PF\n%d %d\n%s\n" % (w, h, repr(float(scale)))).encode("ascii"))
        for row in reversed(rows):
            for px in row:
                f.write(struct.pack("<3f" if scale < 0 else ">3f", *px))


def read_pfm_mean(path):
    """The mean rgb of a PFM file (all pixels), with its scale applied."""
    with open(path, "rb") as f:
        magic = f.readline().strip()
        size = f.readline().split()
        scale = float(f.readline())
        data = f.read()
    assert magic == b"PF"
    w, h = int(size[0]), int(size[1])
    fmt = ("<" if scale < 0 else ">") + "%df" % (w * h * 3)
    values = struct.unpack(fmt, data)
    return tuple(abs(scale) * sum(values[c::3]) / (w * h) for c in range(3))


class Hdr:
    """A decoded Radiance .hdr file: scanlines of rgbe bytes."""

    def __init__(self, data):
        data = bytes(data)
        assert data.startswith(b"#?RADIANCE"), "not a Radiance file"
        blank = data.index(b"\n\n")
        eol = data.index(b"\n", blank + 2)
        line = data[blank + 2:eol].decode("ascii").split()
        assert line[0] == "-Y" and line[2] == "+X", line
        self.height, self.width = int(line[1]), int(line[3])
        pos = eol + 1
        w = self.width
        self.rows = []
        for _ in range(self.height):
            if 8 <= w < 0x8000 and data[pos] == 2 and data[pos + 1] == 2:
                assert (data[pos + 2] << 8 | data[pos + 3]) == w
                pos += 4
                channels = []
                for _c in range(4):
                    out = bytearray()
                    while len(out) < w:
                        n = data[pos]
                        pos += 1
                        if n > 128:
                            out += bytes([data[pos]]) * (n - 128)
                            pos += 1
                        else:
                            out += data[pos:pos + n]
                            pos += n
                    channels.append(bytes(out))
                self.rows.append(channels)
            else:
                flat = data[pos:pos + 4 * w]
                pos += 4 * w
                self.rows.append([flat[c::4] for c in range(4)])
        assert pos == len(data), "trailing bytes"

    def pixel(self, x, y):
        """rgb floats as stb_image decodes them: mantissa * 2^(exponent - 136)."""
        r, g, b, e = (self.rows[y][c][x] for c in range(4))
        if e == 0:
            return (0.0, 0.0, 0.0)
        f = math.ldexp(1.0, e - 136)
        return (r * f, g * f, b * f)

    def argmax(self):
        best, where = -1.0, (0, 0)
        for y in range(self.height):
            reds, exps = self.rows[y][0], self.rows[y][3]
            for x in range(self.width):
                if exps[x] == 0:
                    continue
                value = reds[x] * math.ldexp(1.0, exps[x] - 136)
                if value > best:
                    best, where = value, (x, y)
        return where

    def sphere_mean(self, step=2):
        """The mean rgb over the sphere (rows weighted by sin(theta)), from
        every `step`-th row and column."""
        total, weight = [0.0, 0.0, 0.0], 0.0
        table = [0.0] + [math.ldexp(1.0, e - 136) for e in range(1, 256)]
        for y in range(0, self.height, step):
            w = math.sin((y + 0.5) / self.height * math.pi)
            row = self.rows[y]
            exps = row[3]
            for c in range(3):
                mant = row[c]
                total[c] += w * sum(mant[x] * table[exps[x]] for x in range(0, self.width, step))
            weight += w * len(range(0, self.width, step))
        return tuple(t / weight for t in total)


def latlong_direction(x, y, width, height):
    """The direction of a pixel centre in the layout of a UsdLux dome light
    with +Y up (the OpenEXR lat-long layout: the middle column is +Z, a quarter
    of the width from the left is +X)."""
    phi = (x + 0.5) / width * 2 * math.pi
    theta = (y + 0.5) / height * math.pi
    s = math.sin(theta)
    return (math.sin(phi) * s, math.cos(theta), -math.cos(phi) * s)

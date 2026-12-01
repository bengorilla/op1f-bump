#!/usr/bin/env python3
"""The catalog thumbnail: a line drawing of the T1 page, 300 x 240 (5:4), transparent, for the install page.

The install page shows it at 150 x 120 and, in dark mode, inverts lightness and keeps hue, so it is drawn for a light
background: outlines in the knob colours (the grey darkened to read on white), the shift row lighter. Lines are
anti-aliased from each pixel's distance to the shapes.

    python3 tools/thumbnail.py thumbs/bump.png
"""
import math
import os
import struct
import sys
import zlib

W, H = 300, 240
COLOURS = [(0x3C, 0x60, 0x87), (0x8A, 0x65, 0x3C), (0x6E, 0x70, 0x73), (0xE5, 0x28, 0x17)]   # blue, ochre, grey, red
LINE = 2.0
COLS = [37.5 + 75 * i for i in range(4)]
ROWS = [78.0, 178.0]
BIG = dict(tip=26.0, root=21.0, teeth=16, rim=16.0, hub=6.5, hole=12.0)
SMALL = dict(tip=14.5, root=9.5, teeth=8)
DUTY = 0.45


def gear_distance(dx, dy, tip, root, teeth, rot):
    """Distance from a point to a gear's toothed outline (arcs at tip and root, radial flanks)."""
    r = math.hypot(dx, dy)
    pitch = 2 * math.pi / teeth
    phi = (math.atan2(dy, dx) - rot) % pitch
    in_tooth = phi < DUTY * pitch
    d = abs(r - (tip if in_tooth else root))
    if root <= r <= tip:
        for edge in (0.0, DUTY * pitch, pitch):
            d = min(d, r * abs(phi - edge))
    return d


def seg_distance(px, py, ax, ay, bx, by):
    vx, vy, wx, wy = bx - ax, by - ay, px - ax, py - ay
    t = max(0.0, min(1.0, (wx * vx + wy * vy) / (vx * vx + vy * vy)))
    return math.hypot(px - (ax + t * vx), py - (ay + t * vy))


def shapes():
    """Each shape: (distance function, colour, alpha, filled)."""
    out = []
    for d, cx in enumerate(COLS):
        col = COLOURS[d]
        for row, cy in enumerate(ROWS):
            alpha = 1.0 if row == 0 else 0.45                    # the shift row, dim as on the page
            rot = (0.35 + 0.9 * d + 0.5 * row) * 2 * math.pi / BIG["teeth"]   # a little turn each, not all alike
            bx = cx - 8
            out.append((lambda x, y, bx=bx, cy=cy, rot=rot: gear_distance(x - bx, y - cy, BIG["tip"], BIG["root"], BIG["teeth"], rot), col, alpha, False))
            out.append((lambda x, y, bx=bx, cy=cy: abs(math.hypot(x - bx, y - cy) - BIG["rim"]), col, alpha, False))
            out.append((lambda x, y, bx=bx, cy=cy: abs(math.hypot(x - bx, y - cy) - BIG["hub"]), col, alpha, False))
            mark = rot * 3 - math.pi / 2                          # the marker hole, filled
            mx, my = bx + BIG["hole"] * math.cos(mark), cy + BIG["hole"] * math.sin(mark)
            out.append((lambda x, y, mx=mx, my=my: math.hypot(x - mx, y - my) - 2.6, col, alpha, True))
            sx, sy = bx + 29, cy - 17                             # the small gear, meshed at the upper right
            srot = -rot * 2
            out.append((lambda x, y, sx=sx, sy=sy, srot=srot: gear_distance(x - sx, y - sy, SMALL["tip"], SMALL["root"], SMALL["teeth"], srot), col, alpha, False))
            for a in (srot, srot + math.pi / 2):                  # its plus
                ex, ey = 4.5 * math.cos(a), 4.5 * math.sin(a)
                out.append((lambda x, y, sx=sx, sy=sy, ex=ex, ey=ey: seg_distance(x, y, sx - ex, sy - ey, sx + ex, sy + ey), col, alpha, False))
        bx = cx - 8                                              # the chain: two rails, three links
        y0, y1 = ROWS[0] + BIG["tip"] + 3, ROWS[1] - BIG["tip"] - 3
        for rx in (bx - 3.5, bx + 3.5):
            out.append((lambda x, y, rx=rx, y0=y0, y1=y1: seg_distance(x, y, rx, y0, rx, y1), (0x80, 0x80, 0x80), 0.8, False))
        for k in range(3):
            ly = y0 + (y1 - y0) * (k + 1) / 4
            out.append((lambda x, y, bx=bx, ly=ly: abs(math.hypot(x - bx, y - ly) - 2.0), (0x80, 0x80, 0x80), 0.8, False))
    return out


def render():
    sh = shapes()
    rows = []
    for y in range(H):
        row = bytearray()
        for x in range(W):
            px, py = x + 0.5, y + 0.5
            best_a, best_c = 0.0, (0, 0, 0)
            for f, c, alpha, filled in sh:
                d = f(px, py)
                cover = (0.5 - d) if filled else (LINE / 2 + 0.5 - d)
                cover = max(0.0, min(1.0, cover)) * alpha
                if cover > best_a:
                    best_a, best_c = cover, c
            row += bytes((*best_c, int(round(best_a * 255))))
        rows.append(bytes(row))
    return rows


def png(path, rows):
    raw = b"".join(b"\x00" + r for r in rows)
    chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d) & 0xFFFFFFFF)
    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    open(path, "wb").write(data)
    print("wrote", path, len(data), "bytes")


if __name__ == "__main__":
    png(sys.argv[1] if len(sys.argv) > 1 else "thumbs/bump.png", render())

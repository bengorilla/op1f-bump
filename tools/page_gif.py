#!/usr/bin/env python3
"""Turn tools/page_sim's frames (raw RGB565, 480 x 224 each, captions beside) into a GIF and a PNG of the first frame.

    python3 tools/page_gif.py build/page_frames.bin out/page.gif out/page.png     (make page)
"""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gear_preview as gp                                      # its GIF writer, font and canvas

W, H = 480, 224
src, gif, png = sys.argv[1], sys.argv[2], sys.argv[3]
raw = open(src, "rb").read()
captions = open(src + ".txt").read().splitlines()
count = len(raw) // (W * H * 2)


def rgb(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


zoom, pad, cap = 2, 12, 24
sheets = []
for n in range(count):
    px = struct.unpack_from("<%dH" % (W * H), raw, n * W * H * 2)
    sheet = gp.Canvas(W * zoom + 2 * pad, H * zoom + 2 * pad + cap, (24, 24, 24))
    for y in range(H):
        for x in range(W):
            c = rgb(px[y * W + x])
            for dy in range(zoom):
                row = sheet.px[pad + y * zoom + dy]
                for dx in range(zoom):
                    row[pad + x * zoom + dx] = c
    sheet.text(pad, pad + H * zoom + 8, captions[n] if n < len(captions) else "", (190, 190, 190), 2)
    sheets.append(sheet.px)
gp.write_gif(gif, sheets, 12)

rows = sheets[0]
data = b"".join(b"\x00" + bytes(v for p in row for v in p) for row in rows)
chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d) & 0xFFFFFFFF)
with open(png, "wb") as f:
    f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(data, 9)) + chunk(b"IEND", b""))
print("wrote", gif, "(%d frames) and" % count, png)

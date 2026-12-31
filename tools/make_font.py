#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rasterize Inter into assets/font.bin (only needed to change sizes or faces).

usage: make_font.py Inter-Regular.otf Inter-SemiBold.otf out.bin
Layout, little endian: u32 count, then per font { u16 height, ascent; u32 offset }.
At each offset: 95 glyphs of { u8 w, h; i8 x, y; u16 advance*16; u16 pad; u32 data }
for ASCII 32..126, then 8-bit coverage. All offsets are from the start of the file.
"""
import struct, sys
from PIL import Image, ImageDraw, ImageFont

regular, bold, out = sys.argv[1:]
FACES = [(regular, 19), (bold, 19), (bold, 26), (bold, 44)]

blob = bytearray(struct.pack("<I", len(FACES)) + bytes(8 * len(FACES)))
for i, (path, size) in enumerate(FACES):
    f = ImageFont.truetype(path, size)
    ascent, descent = f.getmetrics()
    table = len(blob)
    struct.pack_into("<HHI", blob, 4 + 8 * i, ascent + descent, ascent, table)
    blob += bytes(12 * 95)
    for g in range(95):
        ch = chr(32 + g)
        x0, y0, x1, y1 = f.getbbox(ch)
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        data = b""
        if w and h:
            im = Image.new("L", (w, h))
            ImageDraw.Draw(im).text((-x0, -y0), ch, font=f, fill=255)
            data = im.tobytes()
        struct.pack_into("<BBbbHHI", blob, table + 12 * g, w, h, x0, y0,
                         round(f.getlength(ch) * 16), 0, len(blob))
        blob += data
    while len(blob) % 4: blob.append(0)
open(out, "wb").write(blob)

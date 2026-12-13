# Makes ui_fonts.c: the smooth (16 shades) letters of every program, from the free font "Rubik" (license: OFL.txt).
# usage: python make_fonts.py Rubik[wght].ttf      (https://github.com/google/fonts/tree/main/ofl/rubik)
import sys
from PIL import Image, ImageFont, ImageDraw
ttf = sys.argv[1]
EXTRA = [0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2013, 0x2014, 0x2022, 0x2026, 0x20AC, 0x2039, 0x203A, 0x2212]
CODES = list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) + EXTRA
# name, weight, pixel size, line height, baseline (pixels from the top), extra width per letter (1/10 pixel)
FONTS = [("font_small", 430, 12.2, 15, 12, 2), ("font_normal", 420, 15.3, 17, 14, 1),
         ("font_bold_s", 620, 11.4, 13, 11, 2), ("font_bold", 620, 14.3, 16, 13, 1)]
out = ["// Made by make_fonts.py from the font Rubik (SIL Open Font License, see OFL.txt). Don't edit.",
       "// Every letter: code (2 bytes), y, width, height, x, advance, then 4 bits per pixel (0 = nothing .. 15 = full).",
       '#include "font.h"', ""]
for name, wght, size, height, base, space in FONTS:
    f = ImageFont.truetype(ttf, size, layout_engine=ImageFont.Layout.BASIC)
    f.set_variation_by_axes([wght])
    cmap = f
    data, n, wid = [], 0, 0
    miss = f.getmask(chr(0xFFFF)).getbbox()
    for c in CODES:
        ch = chr(c)
        im = Image.new("L", (48, 48), 0)
        ImageDraw.Draw(im).text((12, 30), ch, font=f, fill=255, anchor="ls")
        box = im.getbbox()
        adv = int(f.getlength(ch) + space / 10 + 0.5)
        if not box:
            if c not in (0x20, 0xA0): continue
            data += [c & 255, c >> 8, 0, 0, 0, 0, adv]; n += 1; continue
        x0, y0, x1, y1 = box
        w, h = x1 - x0, y1 - y0
        yo = base + (y0 - 30)
        if yo < 0: yo = 0
        bits = []
        for y in range(y0, y1):
            for x in range(x0, x1):
                v = im.getpixel((x, y)) / 255
                bits.append(min(15, int((v ** 0.85) * 15 + 0.5)))     # a touch stronger: thin letters stay readable
        if len(bits) & 1: bits.append(0)
        data += [c & 255, c >> 8, yo, w, h, (x0 - 12) & 255, adv]
        data += [bits[i] << 4 | bits[i + 1] for i in range(0, len(bits), 2)]
        n += 1; wid = max(wid, w)
    data += [0] * 7
    out.append("const font_t %s = {\n    .name = \"%s\", .type = 4, .width = %d, .height = %d, .chars = %d,\n    .data = {" % (name, name[5:], wid, height, n))
    out += ["        " + "".join("%d," % b for b in data[i:i + 32]) for i in range(0, len(data), 32)]
    out.append("    },\n};\n")
    print(name, n, "letters", len(data), "bytes")
open("ui_fonts.c", "w", newline="\n").write("\n".join(out))

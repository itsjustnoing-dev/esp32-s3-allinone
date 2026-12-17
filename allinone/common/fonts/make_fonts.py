# Makes ui_fonts.c: the smooth (16 shades) letters of every program, from the free font "Rubik" (license: OFL.txt).
# usage: python make_fonts.py Rubik[wght].ttf      (https://github.com/google/fonts/tree/main/ofl/rubik)
# needs: pip install freetype-py
#
# Sharp letters: FreeType's "hinting" moves the lines of every letter onto whole pixels, so a line is one bright column
# instead of two grey ones. The place of a letter and the width of a text stay as they were.
import sys
import freetype as ft
ttf = sys.argv[1]
EXTRA = [0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2013, 0x2014, 0x2022, 0x2026, 0x20AC, 0x2039, 0x203A, 0x2212]
CODES = list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) + EXTRA
BIG = list(range(0x20, 0x7F)) + [0xB0] + [c for c in range(0xC0, 0x100)] + [0x2019, 0x2013, 0x20AC]
HUGE = list(range(0x20, 0x7F)) + [0xB0]
# name, weight, pixel size, line height, baseline (pixels from the top), extra width per letter (1/10 pixel), letters, times
# the last two are font_bold 2x and 3x as big: an advance there is exactly 2x / 3x that of font_bold
FONTS = [("font_small", 430, 12.2, 15, 12, 2, CODES, 1), ("font_normal", 420, 15.3, 17, 14, 1, CODES, 1),
         ("font_bold_s", 620, 11.4, 13, 11, 2, CODES, 1), ("font_bold", 620, 14.3, 16, 13, 1, CODES, 1),
         ("font_bold_x2", 590, 28.6, 32, 26, 1, BIG, 2), ("font_bold_x3", 580, 42.9, 48, 39, 1, HUGE, 3)]
out = ["// Made by make_fonts.py from the font Rubik (SIL Open Font License, see OFL.txt). Don't edit.",
       "// Every letter: code (2 bytes), y, width, height, x, advance, then 4 bits per pixel (0 = nothing .. 15 = full).",
       '#include "font.h"', ""]


def face(size, wght):
    f = ft.Face(ttf)
    f.set_var_design_coords([wght])
    f.set_char_size(int(size * 64), 0, 72, 72)
    return f


def ink(f, ch, flags):
    f.load_char(ch, flags | ft.FT_LOAD_RENDER)
    g, b = f.glyph, f.glyph.bitmap
    rows = [bytes(b.buffer[r * b.pitch:r * b.pitch + b.width]) for r in range(b.rows)]
    return g, rows


def middle(rows):                # the middle of the ink, in pixels from the left
    s = sum(sum(r) for r in rows)
    return sum((x + 0.5) * v for r in rows for x, v in enumerate(r)) / s


for name, wght, size, height, base, space, codes, times in FONTS:
    f = face(size, wght)
    small = face(14.3, 620)
    data, n, wid = [], 0, 0
    for c in codes:
        ch = chr(c)
        if not f.get_char_index(ch): continue
        g, soft = ink(f, ch, ft.FT_LOAD_NO_HINTING)
        if times == 1: adv = int(g.advance.x / 64 + space / 10 + 0.5)
        else:
            small.load_char(ch, ft.FT_LOAD_NO_HINTING)
            adv = times * int(small.glyph.advance.x / 64 + 0.1 + 0.5)
        want = g.linearHoriAdvance / 65536
        soft_left = g.bitmap_left
        if not soft or not any(map(any, soft)):
            if c not in (0x20, 0xA0): continue
            data += [c & 255, c >> 8, 0, 0, 0, 0, adv]; n += 1; continue
        mid = soft_left + middle(soft) + (adv - want) / 2     # where the middle of the letter belongs
        g, rows = ink(f, ch, ft.FT_LOAD_FORCE_AUTOHINT | ft.FT_LOAD_TARGET_NORMAL)
        top = g.bitmap_top
        x0 = int(round(mid - middle(rows)))
        # a touch more contrast: no faint grey edge, full lines
        px = [[min(15, max(0, int(((v / 255) ** 0.9 * 1.12 - 0.08) * 15 + 0.5))) for v in r] for r in rows]
        while px and not any(px[0]): px.pop(0); top -= 1
        while px and not any(px[-1]): px.pop()
        while px and not any(r[0] for r in px): px = [r[1:] for r in px]; x0 += 1
        while px and not any(r[-1] for r in px): px = [r[:-1] for r in px]
        yo = max(0, base - top)
        w, h = len(px[0]), len(px)
        bits = [v for r in px for v in r]
        if len(bits) & 1: bits.append(0)
        data += [c & 255, c >> 8, yo, w, h, x0 & 255, adv]
        data += [bits[i] << 4 | bits[i + 1] for i in range(0, len(bits), 2)]
        n += 1; wid = max(wid, w)
    data += [0] * 7
    out.append("const font_t %s = {\n    .name = \"%s\", .type = 4, .width = %d, .height = %d, .chars = %d,\n    .data = {" % (name, name[5:], wid, height, n))
    out += ["        " + "".join("%d," % b for b in data[i:i + 32]) for i in range(0, len(data), 32)]
    out.append("    },\n};\n")
    print(name, n, "letters", len(data), "bytes")
open("ui_fonts.c", "w", newline="\n").write("\n".join(out))

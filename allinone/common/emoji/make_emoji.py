# Makes emoji.bin: every single-character emoji of Google's Noto Color Emoji font (SIL Open Font License,
# see OFL.txt) as a small 16 x 16 picture, packed for the device.
#
#   python make_emoji.py NotoColorEmoji.ttf          (the CBDT font from github.com/googlefonts/noto-emoji, 2D/fonts)
#
# File format (little endian):
#   "EMO1"  u16 count  u16 size(16)  then count x {u32 codepoint, u32 offset, u16 length, u16 0}  (sorted by codepoint)
#   at offset: zlib data: size*size alpha bytes (0..255, in steps of 17), then size*size u16 RGB565 (normal byte order)
# The device puts this file into flash (inside the "launcher" partition, see emoji.c) so it works without an SD card.
import sys, struct, zlib, os
from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont

SIZE = 16
here = os.path.dirname(os.path.abspath(__file__))
ttf = sys.argv[1]

cmap = TTFont(ttf).getBestCmap()
skip = set(range(0x1F1E6, 0x1F200)) | set(range(0x1F3FB, 0x1F400)) | {0x200D, 0xFE0F, 0xFE0E, 0x20E3}
cps = sorted(c for c in cmap if c >= 0x2000 and c not in skip and not (0xE000 <= c <= 0xF8FF) and c < 0xE0000)

font = ImageFont.truetype(ttf, 109)
entries, blob = [], bytearray()
for cp in cps:
    im = Image.new("RGBA", (160, 160), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((8, 8), chr(cp), font=font, embedded_color=True)
    box = im.getbbox()
    if not box:
        continue
    im = im.crop(box)
    w, h = im.size
    side = max(w, h)
    sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    sq.paste(im, ((side - w) // 2, (side - h) // 2))
    small = sq.convert("RGBa").resize((SIZE, SIZE), Image.LANCZOS).convert("RGBA")
    alpha, color = bytearray(), bytearray()
    for r, g, b, a in small.get_flattened_data():
        a = (a + 8) // 17 * 17          # 16 steps compress better, nobody sees the difference
        if a == 0:
            r = g = b = 0
        alpha.append(a)
        color += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
    raw = alpha + color
    z = zlib.compress(bytes(raw), 9)
    entries.append((cp, len(blob), len(z)))
    blob += z

head = 8 + 12 * len(entries)
out = bytearray(b"EMO1" + struct.pack("<HH", len(entries), SIZE))
for cp, off, ln in entries:
    out += struct.pack("<IIHH", cp, head + off, ln, 0)
out += blob
open(os.path.join(here, "emoji.bin"), "wb").write(out)
print(f"{len(entries)} emoji, {len(out) / 1024:.0f} KB -> emoji.bin")

# a preview sheet to look at
cols = 40
rows = (len(entries) + cols - 1) // cols
sheet = Image.new("RGB", (cols * 18, rows * 18), (20, 28, 40))
for i, (cp, off, ln) in enumerate(entries):
    raw = zlib.decompress(bytes(blob[off:off + ln]))
    tile = Image.new("RGBA", (SIZE, SIZE))
    px = []
    for k in range(SIZE * SIZE):
        a = raw[k]
        v, = struct.unpack_from("<H", raw, SIZE * SIZE + k * 2)
        px.append((((v >> 11) & 31) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3, a))
    tile.putdata(px)
    sheet.paste(tile, ((i % cols) * 18 + 1, (i // cols) * 18 + 1), tile)
sheet.save(os.path.join(os.path.dirname(ttf), "emoji_preview.png"))

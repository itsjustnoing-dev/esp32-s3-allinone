# Makes main/flags.c: a tiny 20-pixel flag for every country, 4 bits per pixel with its own 16 colors.
# The pictures come from https://flagcdn.com/w20.zip (public domain).   python make_flags.py w20.zip
import sys, zipfile, zlib, struct

def png(b):
    at, idat, pal, trns = 8, b'', None, b''
    while at < len(b):
        n, = struct.unpack('>I', b[at:at + 4]); t = b[at + 4:at + 8]; d = b[at + 8:at + 8 + n]; at += 12 + n
        if t == b'IHDR': w, h, bits, ct, _, _, il = struct.unpack('>IIBBBBB', d)
        elif t == b'PLTE': pal = [tuple(d[i:i + 3]) for i in range(0, n, 3)]
        elif t == b'tRNS': trns = d
        elif t == b'IDAT': idat += d
    assert not il
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    bpp = max(1, ch * bits // 8); rb = (w * ch * bits + 7) // 8
    raw = zlib.decompress(idat); prev = bytearray(rb); out = []
    for y in range(h):
        f = raw[y * (rb + 1)]; r = bytearray(raw[y * (rb + 1) + 1:(y + 1) * (rb + 1)])
        for i in range(rb):
            a = r[i - bpp] if i >= bpp else 0; u = prev[i]; c = prev[i - bpp] if i >= bpp else 0
            if f == 1: r[i] = (r[i] + a) & 255
            elif f == 2: r[i] = (r[i] + u) & 255
            elif f == 3: r[i] = (r[i] + (a + u) // 2) & 255
            elif f == 4:
                p = a + u - c; pa, pb, pc = abs(p - a), abs(p - u), abs(p - c)
                r[i] = (r[i] + (a if pa <= pb and pa <= pc else u if pb <= pc else c)) & 255
        prev = r
        for x in range(w):
            if bits < 8:
                v = r[x * bits // 8] >> (8 - bits - x * bits % 8) & ((1 << bits) - 1)
                px = pal[v] + ((trns[v] if v < len(trns) else 255),) if ct == 3 else (v * 255 // ((1 << bits) - 1),) * 3 + (255,)
            else:
                p = r[x * bpp:x * bpp + bpp]
                s = bits // 8
                p = p[::s]
                px = pal[p[0]] + ((trns[p[0]] if p[0] < len(trns) else 255),) if ct == 3 else tuple(p) if ct == 6 else tuple(p) + (255,) if ct == 2 else (p[0],) * 3 + ((p[1],) if ct == 4 else (255,))
            out.append(px)
    return w, h, out

z = zipfile.ZipFile(sys.argv[1]); items = []
for n in sorted(z.namelist()):
    code = n.split('/')[-1].split('.')[0]
    if len(code) != 2: continue
    w, h, px = png(z.read(n))
    if w != 20: print(code, w, h); continue
    if h > 15:                                        # (Switzerland, Vatican, Nepal: squeeze them a little)
        px = [px[(y * h // 15) * w + x] for y in range(15) for x in range(w)]; h = 15
    cnt = {}
    for p in px:
        k = None if p[3] < 128 else (p[0] & 0xF8, p[1] & 0xFC, p[2] & 0xF8)
        cnt[k] = cnt.get(k, 0) + 1
    real = {k: [k, c] for k, c in cnt.items() if k is not None}
    to = {k: k for k in real}
    live = {k: c for k, c in cnt.items() if k is not None}
    while len(live) > 15:                             # melt the rarest color into the nearest one
        a = min(live, key=lambda k: live[k])
        b = min((k for k in live if k != a), key=lambda k: sum((i - j) ** 2 for i, j in zip(k, a)))
        live[b] += live.pop(a)
        for k in to:
            if to[k] == a: to[k] = b
    cols = list(live)
    idx = [0 if p[3] < 128 else 1 + cols.index(to[(p[0] & 0xF8, p[1] & 0xFC, p[2] & 0xF8)]) for p in px]
    items.append((code.upper(), h, cols + [(0, 0, 0)] * (15 - len(cols)), idx))
with open(sys.path[0] + '/main/flags.c', 'w', newline='\n') as f:
    f.write('// Made by make_flags.py: %d tiny flags (pictures: flagcdn.com, public domain). 0 = see-through.\n#include "flags.h"\n#include "gfx.h"\n#include <string.h>\n\n' % len(items))
    f.write('typedef struct { char code[3]; uint8_t h; uint16_t pal[15]; uint8_t px[150]; } flag_t;\nstatic const flag_t flags[] = {\n')
    for c, h, pal, idx in items:
        idx = idx + [0] * (300 - len(idx))
        f.write('{"%s",%d,{%s},{%s}},\n' % (c, h, ','.join('0x%X' % (r >> 3 << 11 | g >> 2 << 5 | b >> 3) for r, g, b in pal),
                ','.join(str(idx[i] << 4 | idx[i + 1]) for i in range(0, 300, 2))))
    f.write('''};

bool flag_draw(const char *code, int x, int y)
{
    if (!code || strlen(code) != 2) return false;
    int lo = 0, hi = sizeof(flags) / sizeof(flags[0]) - 1;
    while (lo <= hi)
    {
        int m = (lo + hi) / 2, c = strcasecmp(code, flags[m].code);
        if (c < 0) hi = m - 1;
        else if (c > 0) lo = m + 1;
        else
        {
            const flag_t *f = &flags[m];
            y += (15 - f->h) / 2;
            for (int i = 0; i < f->h * 20; i++)
            {
                int v = i & 1 ? f->px[i / 2] & 15 : f->px[i / 2] >> 4;
                if (v) gfx_rect(x + i % 20, y + i / 20, 1, 1, (uint16_t)(f->pal[v - 1] >> 8 | f->pal[v - 1] << 8));
            }
            return true;
        }
    }
    return false;
}
''')
print(len(items), 'flags')

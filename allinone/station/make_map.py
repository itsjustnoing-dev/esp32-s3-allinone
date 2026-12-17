# Makes main/worldmap.h: a 160 x 80 black and white map of the land (Natural Earth 110m, public domain).
#   python make_map.py ne_110m_land.geojson
import json, sys
W, H = 160, 80
polys = []
for f in json.load(open(sys.argv[1]))['features']:
    g = f['geometry']
    for p in ([g['coordinates']] if g['type'] == 'Polygon' else g['coordinates']): polys.append(p)
def inside(x, y, p):
    c = False
    for r in p:
        for (x1, y1, *_), (x2, y2, *_) in zip(r, r[1:]):
            if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1: c = not c
    return c
boxes = [(min(q[0] for q in p[0]), max(q[0] for q in p[0]), min(q[1] for q in p[0]), max(q[1] for q in p[0]), p) for p in polys]
rows = []
for j in range(H):
    b = 0; row = []
    for i in range(W):
        n = 0
        for dx, dy in ((.25, .25), (.75, .25), (.25, .75), (.75, .75)):
            lon = -180 + (i + dx) * 360 / W; lat = 83 - (j + dy) * 140 / H     # 83 north .. 57 south
            n += any(a <= lon <= b2 and c <= lat <= d and inside(lon, lat, p) for a, b2, c, d, p in boxes)
        b = b << 1 | (n >= 2)
        if i % 8 == 7: row.append(b); b = 0
    rows.append(row)
with open(sys.path[0] + '/main/worldmap.h', 'w', newline='\n') as f:
    f.write('// Made by make_map.py (Natural Earth, public domain): 160 x 80, 1 = land. 83 degrees north .. 57 south\n')
    f.write('static const unsigned char WORLD[80][20] = {\n' + ''.join('{%s},\n' % ','.join(map(str, r)) for r in rows) + '};\n')
for r in rows[::4]: print(''.join('#' if v >> k & 1 else '.' for v in r for k in (7, 5, 3, 1)))

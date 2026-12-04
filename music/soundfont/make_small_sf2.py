# Makes a smaller copy of a SoundFont (.sf2) so it fits in the flash next to more apps.
# Samples recorded at a high rate get a lower one (44.1 kHz -> 22.05 kHz, ~22.5 kHz -> 16 kHz), with a
# low-pass filter first (no harsh sounds). Loops stay in tune: when a loop's length had to be rounded,
# the sample's pitch correction makes up for it. Every instrument and preset stays the same.
#   python make_small_sf2.py TimGM6mb.sf2 TimGM6mb_small.sf2
import struct, sys, math
import numpy as np

src, dst = sys.argv[1], sys.argv[2]
b = open(src, 'rb').read()

def chunks(data, off, end):
    while off < end:
        cid = data[off:off + 4]
        ln = struct.unpack_from('<I', data, off + 4)[0]
        yield cid, off + 8, ln
        off += 8 + ln + (ln & 1)

assert b[:4] == b'RIFF' and b[8:12] == b'sfbk'
lists = {}
for cid, o, ln in chunks(b, 12, len(b)):
    assert cid == b'LIST'
    lists[b[o:o + 4]] = (o + 4, o + ln)
sub = {}
for name in (b'sdta', b'pdta'):
    o, e = lists[name]
    for cid, o2, l2 in chunks(b, o, e):
        sub[cid] = (o2, l2)
smpl = np.frombuffer(b, dtype='<i2', count=sub[b'smpl'][1] // 2, offset=sub[b'smpl'][0])

# which samples loop (instrument zones: generator 53 = sample, 54 = sample mode)
def table(tag, fmt, size):
    o, l = sub[tag]
    return [struct.unpack_from(fmt, b, o + i * size) for i in range(l // size)]
igen = table(b'igen', '<HH', 4)
ibag = table(b'ibag', '<HH', 4)
looped = set()
for z in range(len(ibag) - 1):
    sid, mode = None, 0
    for g in igen[ibag[z][0]:ibag[z + 1][0]]:
        if g[0] == 53: sid = g[1]
        if g[0] == 54: mode = g[1] & 3
    if sid is not None and mode in (1, 3): looped.add(sid)

shdr = table(b'shdr', '<20sIIIIIBbHH', 46)

def new_rate(rate):
    if rate >= 30000: return rate // 2
    if 22200 <= rate <= 22600: return 16000
    return rate

def lowpass(x, cutoff):   # cutoff as a part of the old rate (0..0.5)
    n = 63
    t = np.arange(n) - (n - 1) / 2
    h = 2 * cutoff * np.sinc(2 * cutoff * t) * np.hamming(n)
    h /= h.sum()
    y = np.convolve(x, h, mode='full')   # (also works for samples shorter than the filter)
    return y[(n - 1) // 2:(n - 1) // 2 + len(x)]

out = []
pos = 0
new_shdr = []
saved = 0
for i, (name, s, e, sl, el, rate, op, pc, link, typ) in enumerate(shdr):
    if i == len(shdr) - 1:   # "EOS", the last record
        new_shdr.append((name, 0, 0, 0, 0, 0, op, pc, link, typ))
        continue
    data = smpl[s:e].astype(np.float64)
    nr = new_rate(rate)
    if nr != rate and len(data) > 8:
        r = nr / rate
        f = lowpass(data, 0.45 * r)
        n_new = max(1, int(round(len(data) * r)))
        xs = np.arange(n_new) / r
        res = np.interp(xs, np.arange(len(data)), f)
        res = np.clip(np.round(res), -32768, 32767).astype('<i2')
        nsl = int(round((sl - s) * r))
        nel = int(round((el - s) * r))
        nsl = max(0, min(nsl, n_new - 1))
        nel = max(nsl + 1, min(nel, n_new))
        if i in looped and el > sl:
            want = (el - sl) * r
            got = nel - nsl
            cents = 1200 * math.log2(got / want)
            pc = int(max(-127, min(127, round(pc + cents))))
        saved += (len(data) - n_new) * 2
        data_out, rate_out = res, nr
    else:
        data_out = smpl[s:e].astype('<i2')
        nsl, nel, rate_out = sl - s, el - s, rate
    start = pos
    out.append(data_out.tobytes())
    out.append(b'\0' * 92)   # 46 zero samples after each sample (SoundFont rule)
    pos += len(data_out) + 46
    new_shdr.append((name, start, start + len(data_out), start + nsl, start + nel, rate_out, op, pc, link, typ))

smpl_bytes = b''.join(out)
shdr_bytes = b''.join(struct.pack('<20sIIIIIBbHH', *r) for r in new_shdr)

def chunk(cid, data):
    return cid + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'')

# INFO: copied as it was. sdta: the new samples. pdta: copied, with the new sample headers.
o, e = lists[b'INFO']
info = b'LIST' + struct.pack('<I', e - o + 4) + b'INFO' + b[o:e]
sdta_body = b'sdta' + chunk(b'smpl', smpl_bytes)
sdta = b'LIST' + struct.pack('<I', len(sdta_body)) + sdta_body
pd = b'pdta'
o, e = lists[b'pdta']
for cid, o2, l2 in chunks(b, o, e):
    pd += chunk(cid, shdr_bytes if cid == b'shdr' else b[o2:o2 + l2])
pdta = b'LIST' + struct.pack('<I', len(pd)) + pd
body = b'sfbk' + info + sdta + pdta
open(dst, 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
print('%s: %d bytes (was %d, samples %d KB smaller)' % (dst, 8 + len(body), len(b), saved // 1024))

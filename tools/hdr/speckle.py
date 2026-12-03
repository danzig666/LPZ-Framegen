"""Speckle metric for LPZ recordings: fraction of generated pixels whose colour lies outside the 3x3 min/max
(plus a tolerance) of BOTH the previous and the current frame at the same place. Also the fraction that is
brighter than both by a margin (the 'white dot' kind).
usage: python -I speckle.py <rec dir> hdr|sdr [tol]
hdr: packed 10:10:10:2 (R low); sdr: RGBA8. Values compared as 0..1 code values."""
import sys, os, array

W, H = 640, 360
rec, kind = sys.argv[1], sys.argv[2]
tol = float(sys.argv[3]) if len(sys.argv) > 3 else 0.06

def load(path):
    a = array.array('I'); a.frombytes(open(path, 'rb').read())
    if kind == 'hdr':
        return [((v & 1023) / 1023, ((v >> 10) & 1023) / 1023, ((v >> 20) & 1023) / 1023) for v in a]
    lut = [SDR2PQ(i / 255) for i in range(256)] if PQ_SPACE else [i / 255 for i in range(256)]
    return [(lut[v & 255], lut[(v >> 8) & 255], lut[(v >> 16) & 255]) for v in a]

# SDR compared in HDR code values: sRGB -> linear -> 203 nits white -> PQ (pass 'sdr' for this, 'sdrraw' for raw codes)
PQ_SPACE = kind == 'sdr'
if kind == 'sdrraw': kind = 'sdr'
def SDR2PQ(c):
    l = c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    y = l * 203 / 10000; m1, m2, c1, c2, c3 = 0.1593017578125, 78.84375, 0.8359375, 18.8515625, 18.6875
    p = y ** m1; return ((c1 + c2 * p) / (1 + c3 * p)) ** m2

def lum(c): return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]

def boxes(img):
    L = [lum(c) for c in img]; mn = [0.0] * (W * H); mx = [0.0] * (W * H)
    for y in range(H):
        for x in range(W):
            lo, hi = 9.0, -9.0
            for dy in (-1, 0, 1):
                yy = min(max(y + dy, 0), H - 1)
                for dx in (-1, 0, 1):
                    v = L[yy * W + min(max(x + dx, 0), W - 1)]
                    if v < lo: lo = v
                    if v > hi: hi = v
            mn[y * W + x] = lo; mx[y * W + x] = hi
    return L, mn, mx

def metric(pre, tag):
    g = [lum(c) for c in load(os.path.join(rec, pre + 'gerado' + tag + '.rgba'))]
    Lp, pmn, pmx = boxes(load(os.path.join(rec, pre + 'anterior' + tag + '.rgba')))
    Lc, cmn, cmx = boxes(load(os.path.join(rec, pre + 'atual' + tag + '.rgba')))
    out = bright = moving = 0
    for i in range(W * H):
        if abs(Lp[i] - Lc[i]) > 0.02: moving += 1
        inP = pmn[i] - tol <= g[i] <= pmx[i] + tol; inC = cmn[i] - tol <= g[i] <= cmx[i] + tol
        if not inP and not inC:
            out += 1
            if g[i] > pmx[i] + tol and g[i] > cmx[i] + tol: bright += 1
    n = W * H
    return out / n * 100, bright / n * 100, moving / n * 100

pres = sorted({n.split('_')[0] + '_' for n in os.listdir(rec) if n.endswith('gerado.rgba')})
print('tol %.3f  (%% of pixels)            outside  brighter  moving' % tol)
tot = {'': [0, 0, 0], '_zoom': [0, 0, 0]}
for p in pres:
    for tag in ('', '_zoom'):
        if not os.path.exists(os.path.join(rec, p + 'anterior' + tag + '.rgba')): continue
        o, b, m = metric(p, tag)
        tot[tag][0] += o; tot[tag][1] += b; tot[tag][2] += m
        print('%s%-12s %7.2f  %7.2f  %6.1f' % (p, tag or '_full', o, b, m))
for tag, (o, b, m) in tot.items():
    print('mean %-6s %7.2f  %7.2f  %6.1f' % (tag or 'full', o / len(pres), b / len(pres), m / len(pres)))

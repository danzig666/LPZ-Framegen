"""Decode LPZ HDR-test captures (.rgba, 640x360, packed 10:10:10:2, R in the low bits, PQ coded) to PNG.
usage: python -I rec2png.py <rec dir> <out dir> [prefix ...]
Writes <name>.png (PQ code values shown as-is, 8-bit) and stats (alpha, max values) to stdout."""
import sys, os, struct, zlib, array

W, H = 640, 360

def load(path):
    a = array.array('I'); a.frombytes(open(path, 'rb').read()); return a

def png(path, w, h, rgb):
    raw = bytearray()
    for y in range(h):
        raw.append(0); raw += rgb[y * w * 3:(y + 1) * w * 3]
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(bytes(raw), 6)) + chunk(b'IEND', b''))

def decode(a):
    rgb = bytearray(len(a) * 3); alpha = [0, 0, 0, 0]; mx = 0
    for i, v in enumerate(a):
        r, g, b = v & 1023, (v >> 10) & 1023, (v >> 20) & 1023
        alpha[v >> 30] += 1; mx = max(mx, r, g, b)
        rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2] = r >> 2, g >> 2, b >> 2
    return rgb, alpha, mx

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
pre = sys.argv[3:]
for n in sorted(os.listdir(src)):
    if not n.endswith('.rgba') or (pre and not any(n.startswith(p) for p in pre)): continue
    a = load(os.path.join(src, n))
    if len(a) != W * H: print(n, 'size', len(a)); continue
    rgb, alpha, mx = decode(a)
    png(os.path.join(out, n[:-5] + '.png'), W, H, rgb)
    print(n, 'alpha counts', alpha, 'max code', mx)

# Draws launcher.ico: a pale crescent and a small red moon on a dark plum tile (own drawing).
import struct, zlib, os
SS = 4
def inside(cx, cy, r, x, y): return (x-cx)**2 + (y-cy)**2 <= r*r
def tile(x, y, r=0.2):
    qx, qy = max(abs(x-.5)-(.5-r), 0), max(abs(y-.5)-(.5-r), 0)
    return qx*qx + qy*qy <= r*r
def color(x, y):
    if not tile(x, y): return (0, 0, 0, 0)
    if inside(.46, .5, .32, x, y) and not inside(.60, .42, .27, x, y): return (240, 226, 200, 255)
    if inside(.66, .40, .11, x, y): return (200, 48, 62, 255)
    t = y
    return (int(58-24*t), int(30-12*t), int(72-26*t), 255)
def png(n):
    raw = bytearray()
    for j in range(n):
        raw.append(0)
        for i in range(n):
            s = [0]*4
            for a in range(SS):
                for b in range(SS):
                    c = color((i+(b+.5)/SS)/n, (j+(a+.5)/SS)/n)
                    for k in range(3): s[k] += c[k]*c[3]
                    s[3] += c[3]
            raw += bytes([*(s[k]//s[3] if s[3] else 0 for k in range(3)), s[3]//(SS*SS)])
    def chunk(t, d): return struct.pack('>I', len(d))+t+d+struct.pack('>I', zlib.crc32(t+d))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 6, 0, 0, 0))+chunk(b'IDAT', zlib.compress(bytes(raw), 9))+chunk(b'IEND', b'')
sizes = [16, 20, 24, 32, 48, 64, 256]
imgs = [png(n) for n in sizes]
off = 6+16*len(sizes); out = struct.pack('<HHH', 0, 1, len(sizes))
for n, p in zip(sizes, imgs):
    out += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(p), off); off += len(p)
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'launcher.ico'), 'wb').write(out+b''.join(imgs))

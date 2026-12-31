"""Looks into the captures that F9 writes, without the game.

  py tools/dev/picture/capture.py info captures\\capture_1.bin               what is there, which buffers, how much was drawn
  py tools/dev/picture/capture.py png captures\\capture_1.bin shown.png       the picture on the screen
  py tools/dev/picture/capture.py png captures\\capture_1.bin b.png --at 336 --width 8 --size 512x448    any buffer (page number, width / 64)
  py tools/dev/picture/capture.py flips captures\\capture_1.bin.flips out\\test\\flips     the last pictures before F9 as PNGs, with two
        numbers per picture that make a broken one stand out: change against the one before, and single odd pixels per thousand

Files of one capture (PS2X_GSDUMP=<name>.bin; number 1, 2, ... is added):
  .bin       4 MB video memory at the moment of the key        .gif      the GIF packets that were drawn after it (one picture)
  .txt       display registers and the last draws              .ram      32 MB main memory of the game
  .vu1       memory and code of the VU1                        .pre, .pre.gif   the same one picture earlier
  .flips, .flips.txt   the last pictures, only with PS2X_GSDUMP_HISTORY=<n>: 4 MB each
They hold parts of the game: never put them into the repository."""
import re
import struct
import sys
import zlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

BLOCK32 = ((0, 1, 4, 5, 16, 17, 20, 21), (2, 3, 6, 7, 18, 19, 22, 23), (8, 9, 12, 13, 24, 25, 28, 29), (10, 11, 14, 15, 26, 27, 30, 31))
WORD32 = ((0, 1, 4, 5, 8, 9, 12, 13), (2, 3, 6, 7, 10, 11, 14, 15))
BLOCK16 = ((0, 2, 8, 10), (1, 3, 9, 11), (4, 6, 12, 14), (5, 7, 13, 15), (16, 18, 24, 26), (17, 19, 25, 27), (20, 22, 28, 30), (21, 23, 29, 31))
BLOCK16S = ((0, 2, 16, 18), (1, 3, 17, 19), (8, 10, 24, 26), (9, 11, 25, 27), (4, 6, 20, 22), (5, 7, 21, 23), (12, 14, 28, 30), (13, 15, 29, 31))
WORD16 = ((0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27), (4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31))


def picture(vram, block, width, psm, w, h, x0=0, y0=0):
    """Rows of RGB bytes out of the video memory; psm 0 and 1 = 32 and 24 bits, 2 and 10 = 16 bits."""
    rows, width = [], max(width, 1)
    if psm in (0, 1):
        words = memoryview(vram).cast('I')
        for y in range(y0, y0 + h):
            row, blocks, order = bytearray(), BLOCK32[y % 32 // 8], WORD32[y % 2]
            for x in range(x0, x0 + w):
                v = words[((block + (y // 32 * width + x // 64) * 32 + blocks[x % 64 // 8]) * 64 + y % 8 // 2 * 16 + order[x % 8]) & 0xFFFFF]
                row += bytes((v & 255, v >> 8 & 255, v >> 16 & 255))
            rows.append(bytes(row))
    elif psm in (2, 10):
        words = memoryview(vram).cast('H')
        for y in range(y0, y0 + h):
            row, blocks, order = bytearray(), (BLOCK16S if psm == 10 else BLOCK16)[y % 64 // 8], WORD16[y % 2]
            for x in range(x0, x0 + w):
                v = words[((block + (y // 64 * width + x // 64) * 32 + blocks[x % 64 // 16]) * 128 + y % 8 // 2 * 32 + order[x % 16]) & 0x1FFFFF]
                row += bytes(((v & 31) << 3, (v >> 5 & 31) << 3, (v >> 10 & 31) << 3))
            rows.append(bytes(row))
    else:
        raise c.Stop(f'format {psm} is not a picture format (0, 1, 2, 10)')
    return rows


def write_png(path, rows):
    part = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + part(b'IHDR', struct.pack('>IIBBBBB', len(rows[0]) // 3, len(rows), 8, 2, 0, 0, 0)) +
                           part(b'IDAT', zlib.compress(b''.join(b'\0' + r for r in rows), 6)) + part(b'IEND', b''))


def shown(pmode, fb1, d1, fb2, d2):
    """(block, width, psm, w, h, x, y) of the picture on the screen."""
    fb, d = (fb2, d2) if not pmode & 1 and pmode & 2 else (fb1, d1)
    width = fb >> 9 & 63
    w = min(((d >> 32 & 0xFFF) + 1) // ((d >> 23 & 15) + 1), max(width, 1) * 64)
    return (fb & 511) * 32, width, fb >> 15 & 31, w, min((d >> 44 & 0x7FF) + 1, 1024), fb >> 32 & 0x7FF, fb >> 43 & 0x7FF


def registers(text):
    v = dict(re.findall(r'(pmode|dispfb1|display1|dispfb2|display2)=([0-9a-f]+)', text))
    if len(v) != 5:
        raise c.Stop('The .txt file of the capture has no display registers.')
    return [int(v[k], 16) for k in ('pmode', 'dispfb1', 'display1', 'dispfb2', 'display2')]


def video_memory(path):
    b = Path(path).read_bytes()
    if len(b) != 4 << 20:
        raise c.Stop(f'{path} is not a capture (4 MB of video memory)')
    return b


def info(path):
    print(f'video memory: {len(video_memory(path)) >> 20} MB')
    for end in ('.gif', '.txt', '.ram', '.vu1', '.pre', '.pre.gif', '.flips', '.flips.txt'):
        f = Path(path + end)
        if f.is_file():
            print(f'{end:11}{f.stat().st_size / 1e6:9.1f} MB')
    text = Path(path + '.txt')
    if text.is_file():
        t = text.read_text(errors='replace')
        block, width, psm, w, h, x, y = shown(*registers(t))
        print(f'on the screen: buffer at page {block // 32}, width {width} x 64, format {psm}, {w} x {h} from {x}, {y}')
        for l in t.splitlines()[1:3]:
            print(l)
    gif = Path(path + '.gif')
    if gif.is_file():
        b, at, n, kinds = gif.read_bytes(), 0, 0, {}
        while at + 12 <= len(b):
            mark, _, size = struct.unpack_from('<III', b, at)
            if mark != 0x50464947:
                raise c.Stop(f'{gif} is damaged at byte {at}')
            if size >= 16:
                k = ('registers', 'registers in a row', 'image', 'image')[b[at + 12 + 7] >> 2 & 3]
                kinds[k] = kinds.get(k, 0) + size
            at, n = at + 12 + size, n + 1
        print(f'{n} packets for one picture, {len(b) / 1e6:.2f} MB; by the first tag: ' + ', '.join(f'{k} {v / 1e6:.2f} MB' for k, v in kinds.items()))


def flips(path, to):
    before = None
    print('flip picture  page format size       change  odd pixels per thousand')
    with open(path, 'rb') as f:
        for l in Path(path + '.txt').read_text().splitlines():
            if not l.strip() or l.startswith('#'):
                continue
            a = l.split()
            vram = f.read(4 << 20)
            if len(vram) < 4 << 20:
                raise c.Stop('The .flips file is shorter than its list.')
            s = shown(*[int(x, 16) for x in a[2:7]])
            rows = picture(vram, *s)
            write_png(Path(to) / f'flip-{int(a[0]):03}.png', rows)
            all_ = b''.join(rows)
            change = sum(abs(x - y) for x, y in zip(all_, before)) / len(all_) if before and len(before) == len(all_) else -1
            before, odd = all_, 0
            far = lambda p, i, q, j: abs(p[i] - q[j]) + abs(p[i + 1] - q[j + 1]) + abs(p[i + 2] - q[j + 2]) > 120
            for y in range(1, len(rows) - 1):
                r, up, down = rows[y], rows[y - 1], rows[y + 1]
                odd += sum(far(r, i, r, i - 3) and far(r, i, r, i + 3) and far(r, i, up, i) and far(r, i, down, i) for i in range(3, len(r) - 3, 3))
            print(f'{a[0]:>4} {a[1]:>7} {s[0] // 32:5} {s[2]:6} {s[3]:4}x{s[4]:<4} {change:8.2f} {odd * 1000 / (s[3] * s[4]):8.2f}', flush=True)


def main():
    p = c.parser(__doc__)
    p.add_argument('what', choices=('info', 'png', 'flips'))
    p.add_argument('capture')
    p.add_argument('out', nargs='?')
    p.add_argument('--at', type=int, metavar='PAGE')
    p.add_argument('--width', type=int, default=8)
    p.add_argument('--format', type=int, default=0)
    p.add_argument('--size', default='512x448')
    o = p.parse_args()
    if not Path(o.capture).is_file():
        raise c.Stop(f'{o.capture} does not exist')
    if o.what == 'info':
        return info(o.capture)
    if not o.out:
        p.error('where to?')
    if o.what == 'flips':
        return flips(o.capture, o.out)
    if o.at is not None:
        w, h = map(int, o.size.split('x'))
        s = (o.at * 32, o.width, o.format, w, h)
    else:
        s = shown(*registers(Path(o.capture + '.txt').read_text(errors='replace')))
    write_png(o.out, picture(video_memory(o.capture), *s))
    print(f'{o.out}: {s[3]} x {s[4]}, page {s[0] // 32}')


if __name__ == '__main__':
    c.main(main)

"""Random lists of drawing commands: eight drawing threads must make the same picture as one. Finds mistakes in the order of the threads.

  py tools/dev/testbuild.py replay                                        once, builds the program
  py tools/dev/picture/lists.py sprites 200 --seed 3                      200 lists of large sprites (copies, fades, own target, depth)
  py tools/dev/picture/lists.py palettes 100                              palettes loaded and written between textured draws
  py tools/dev/picture/lists.py edge 50                                   draws past the edge of a buffer: 5 lists, each drawn 10 times
  py tools/dev/picture/lists.py sprites 200 --env PS2X_GS_ROW_SPRITE=0    other settings for the eight threads
  py tools/dev/picture/lists.py sprites 200 --other out/test/bin/replay-old.exe    against another version (one thread there)

A list that differs is kept in out/test/lists/. Limits of these lists, learned the hard way: no draw passes column 64 * buffer width
except in "edge", and a texture flush follows each upload of a palette, as in games; without that the PS2's own result is open."""
import os
import random
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

HEAD = (0x50464947, 0)
OX, OY = 1792 * 16, 1824 * 16
ONE_THREAD = dict(PS2X_GS_ROW_SPRITE='0', PS2X_GS_SKIP_NOTHING='0', PS2X_GS_ALIGN='0')


def packet(b):
    return struct.pack('<III', *HEAD, len(b)) + b


def registers(regs):
    """One GIF packet that sets (register, value) pairs."""
    return packet(struct.pack('<QQ', len(regs) | 1 << 15 | 1 << 60, 14) + b''.join(struct.pack('<QQ', v & (2 ** 64 - 1), r) for r, v in regs))


def upload(data, block, width, w, h, psm=0, x=0, y=0, flush=True):
    out = registers([(0x50, block << 32 | width << 48 | psm << 56), (0x51, x << 32 | y << 48), (0x52, w | h << 32), (0x53, 0)])
    data += bytes(-len(data) % 16)
    for i in range(0, len(data), 0x70000):
        p = data[i:i + 0x70000]
        out += packet(struct.pack('<QQ', len(p) // 16 | 1 << 15 | 2 << 58, 0) + p)
    return out + (registers([(0x3F, 0)]) if flush else b'')


def bits(v):
    return struct.unpack('<I', struct.pack('<f', v))[0]


def sprites(R):
    """60 large sprites, one after another: copies, scaled copies, blends, fades, with depth, on two or three buffers."""
    out = []
    for _ in range(60):
        ctx, fb, fpsm, zpsm = R.randint(0, 1), R.choice([0, 0, 112, 112, 336]), R.choice([1, 1, 1, 0]), R.choice([1, 1, 0])
        even = (lambda v: v & ~7) if R.random() < .6 else (lambda v: v)
        x0, y0 = even(R.choice([0, 0, R.randint(0, 500)])), R.choice([0, 0, R.randint(0, 440)])
        x1 = min(512, max(x0 + 1, even(R.choice([128, 129, 256, 257, 384, 385, 512, 512, 512, R.randint(x0 + 1, 512)]))))
        y1 = R.choice([448, R.randint(y0 + 1, 448)])
        scissor = R.choice([(0, 511, 0, 447)] * 3 + [(R.randint(0, 200), R.randint(200, 511), R.randint(0, 200), R.randint(200, 447))])
        ox, oy = R.choice([(OX, OY), (0, 0), (2048 * 16 + 8, 2048 * 16 + 8)])
        tme, fst, own = R.random() < .65, R.random() < .93, R.random() < .12
        tex = fb * 32 if own else R.choice([p for p in (0, 3584, 10752) if p != fb * 32])
        tpsm, (tw, th) = R.choice([0, 1]), R.choice([(9, 9)] * 4 + [(10, 10), (8, 8), (9, 8)])
        du, dv = (0, 0) if own else (R.choice([0] * 6 + [8, -8, 16, 1, -3, 64]), R.choice([0] * 5 + [1, -1, 7, -32]))
        su, sv = (0, 0) if own else R.choice([(0, 0)] * 9 + [(1, 0), (0, -1), (-1, -1)])
        u0, v0, u1, v1 = x0 + du, y0 + dv, x1 + du + su, y1 + dv + sv
        clamp = R.choice([0, 0, 5, 5, 1, 4, 10 | 511 << 14 | 447 << 34, 10 | 16 << 4 | 300 << 14 | 8 << 24 | 200 << 34, 15 | 0x1F0 << 4 | 3 << 14 | 0x1F0 << 24 | 1 << 34])
        test = R.choice([0x30000, 0, 0x3001, 0x33001, 0x53001, 0x73001, 0x3000D, 0x51001, 0x71001, 0x50000, 0x70000, 0x10000, 0x30003, 0x53003, 0x31001, 0x32001,
                         0x3380B, 0x34000, 0x3C000, 0x5180F, R.getrandbits(19)])
        alpha = R.choice([0x44, 0x44, 0x44, 0x48, 0x42, 0x8000000064, 0x4000000068, 0x4000000062,
                          (R.choice([0, 1, 2]) | R.choice([0, 1, 2]) << 2 | R.choice([0, 1, 2]) << 4 | R.choice([0, 1, 2]) << 6) | R.getrandbits(8) << 32])
        rare, filters = 9, [0x60, 0x60, 0, 1, 0x61]
        if tme and not own and R.random() < .5:  # what the drawing threads take from the graphics chip: plain and scaled copies
            fst, rare, filters = True, 99, [0x60, 0]
            clamp, test, alpha = R.choice([0, 5]), R.choice([0, 0x30000, 0x33001, 0x53001, 0x73001, 0x50000, 0x3001]), R.choice([0x44, 0x48, 0x42, 0x8000000064])
            a, b = (R.randint(0, 100), R.randint(100, 512)), (R.randint(0, 100), R.randint(100, 448))
            kind = R.choice(['half', 'v', 'u', 'uv', 'same'])
            (u0, u1), (v0, v1) = (a if 'u' in kind else (x0, x1)), (b if 'v' in kind else (y0, y1))
            if kind == 'half':
                v0, v1 = y0 // 2, y0 // 2 + (y1 - y0) // 2
            if 'u' in kind:
                filters = [0]
        if min(u0, v0, u1, v1) < 0:
            u0, v0, u1, v1 = x0, y0, x1, y1
        part = R.choice([0, 0, 0, 8, 15])
        color = R.choice([0x80808080, 0, 0x14808080, 0x0B000000, 0x80FFFFFF, R.getrandbits(32), R.getrandbits(32), R.getrandbits(24)])
        z = R.choice([0, 0xFFFFFF, 0x800000, R.getrandbits(24), 0xFFFFFFFF if zpsm == 0 else 1])
        regs = [(0x18 + ctx, ox | oy << 32), (0x40 + ctx, scissor[0] | scissor[1] << 16 | scissor[2] << 32 | scissor[3] << 48),
                (0x4C + ctx, fb | 8 << 16 | fpsm << 24 | R.choice([0] * rare + [0xFF, R.getrandbits(32)]) << 32), (0x4E + ctx, 224 | zpsm << 24 | (R.random() < .25) << 32),
                (0x47 + ctx, test), (0x42 + ctx, alpha), (0x3B, R.choice([0x80, 0, 0x40, R.getrandbits(8)]) | (R.random() < .3) << 15 | 0x80 << 32),
                (0x49, R.random() < .1), (0x4A + ctx, R.random() < .1),
                (6 + ctx, tex | 8 << 14 | tpsm << 20 | tw << 26 | th << 30 | R.choice([1, 0]) << 34 | R.choice([0, 0, 0, 0, 1, 2, 3]) << 35),
                (0x14 + ctx, R.choice(filters)), (8 + ctx, clamp),
                (0, 6 | tme << 4 | (R.random() < .05) << 5 | (R.random() < .6) << 6 | fst << 8 | ctx << 9), (0x3D, R.getrandbits(24))]
        corners = R.choice([((x0, y0, u0, v0), (x1, y1, u1, v1))] * 8 + [((x1, y0, u1, v0), (x0, y1, u0, v1)), ((x1, y1, u1, v1), (x0, y0, u0, v0))])
        for x, y, u, v in corners:
            regs.append((1, color | bits(1.0) << 32))
            regs.append((3, (u * 16 + part) & 0x3FFF | ((v * 16 + part) & 0x3FFF) << 16) if fst else (2, bits(u / (1 << tw)) | bits(v / (1 << th)) << 32))
            regs.append((5, (ox + x * 16) & 0xFFFF | ((oy + y * 16) & 0xFFFF) << 16 | z << 32))
        out.append(registers(regs))
    return b''.join(out)


def palettes(R):
    """Palettes uploaded, drawn into and loaded again and again between textured draws."""
    size = lambda w, h, psm: w * h * (2 if psm in (2, 10) else 4)
    out = [upload(R.randbytes(size(512, 448, 0)), 0, 8, 512, 448), upload(R.randbytes(size(512, 256, 0)), 11000, 8, 512, 256)]
    page = R.randrange(400, 480)
    pals = [(page * 32 + R.choice([0, 0, 4, 8, 12, 16, 20, 24, 28, 30, 32, 40]), R.choice([0, 0, 0, 0, 2, 10])) for _ in range(R.randint(2, 6))]
    last = None
    for _ in range(60):
        r = R.random()
        if r < .22:
            block, psm = R.choice(pals)
            w, h = R.choice([(16, 16), (16, 16), (16, 16), (8, 2), (16, 8), (8, 16)])
            psm = psm if R.random() < .9 else 0
            out.append(upload(R.randbytes(size(w, h, psm)), block, 1, w, h, psm, R.choice([0] * 12 + [8]), R.choice([0] * 12 + [8])))
        elif r < .26:
            w = R.choice([64, 128])
            out.append(upload(R.randbytes(size(w, 32, 0)), page * 32, 8, w, 32))
        elif r < .28:
            out.append(registers([(0x3F, 0)]))
        for _ in range(R.randint(1, 5)):
            ctx = R.randint(0, 1)
            block, psm = last = last if last and R.random() < .35 else R.choice(pals)
            on_palettes = R.random() < .12
            fbp, fbw, x1, y1 = (page, R.choice([1, 2]), 63, 31) if on_palettes else (R.choice([0, 112]), 8, 511, 447)
            tpsm = R.choice([0x13, 0x13, 0x13, 0x14, 0x14, 0x1B, 0x24, 0x2C, 0])
            tex = page * 32 if R.random() < .15 else R.choice([11000, R.randint(10900, 11300)])
            tw, th = R.choice([(6, 6), (7, 7), (8, 6), (5, 5)])
            csa = R.choice([0, 0, 0, 0, 1, 2, 8, 15]) if tpsm in (0x14, 0x24, 0x2C) or R.random() < .2 else 0
            tex0 = (tex | R.choice([2, 8]) << 14 | tpsm << 20 | tw << 26 | th << 30 | 1 << 34 | 1 << 35 | block << 37 | psm << 51 | csa << 56 |
                    R.choice([1, 1, 1, 1, 1, 1, 0, 2, 3, 4, 4, 5, 5]) << 61)
            regs = [(0x18 + ctx, OX | OY << 32), (0x40 + ctx, x1 << 16 | y1 << 48), (0x4C + ctx, fbp | fbw << 16), (0x4E + ctx, 224 | 1 << 24 | 1 << 32),
                    (0x47 + ctx, 0x30000), (0x42 + ctx, 0x44), (0x3B, 0x80 << 32), (0x49, 0), (0x4A + ctx, 0), (6 + ctx, tex0)]
            if R.random() < .5:
                regs.append((6 + ctx, tex0))  # the same load again
            if R.random() < .85:
                regs += [(0x14 + ctx, R.choice([0, 0x60])), (8 + ctx, 0), (0, R.choice([6, 6, 4]) | 1 << 4 | 1 << 8 | ctx << 9)]
                big, cx, cy = R.choice([40, 120, 400]), R.randint(0, x1), R.randint(0, y1)
                for _ in range(R.choice([2, 2, 4, 6])):
                    x, y = (max(0, min(2047, m + R.randint(-big, big))) for m in (cx, cy))
                    regs += [(1, R.getrandbits(32) | 0x3F800000 << 32), (3, R.randrange(1 << (tw + 4)) | R.randrange(1 << (th + 4)) << 16),
                             (5, (OX + x * 16) & 0xFFFF | ((OY + y * 16) & 0xFFFF) << 16)]
            out.append(registers(regs))
            if on_palettes:
                out.append(registers([(0x3F, 0)]))
    return b''.join(out)


def edge(R):
    """Pairs of draws or uploads where one reaches past the width of its buffer into the rows (another thread's) further down.
    Six slow draws on the pages of one of them keep it back; the other one must not overtake it."""
    def tex(page, width, psm, tw, th):
        return page * 32 | width << 14 | psm << 20 | tw << 26 | th << 30 | 1 << 34 | 1 << 35

    def sprite(fbp, fbw, x1, y1, rect, tex0=None, clamp=0, blend=0, uv=(0, 0, 16, 16)):
        r = [(0x18, OX | OY << 32), (0x40, x1 << 16 | y1 << 48), (0x4C, fbp | fbw << 16), (0x4E, 224 | 1 << 24 | 1 << 32), (0x47, 0x30000), (0x42, 0x44),
             (0x3B, 0x80 << 32), (0x49, 0), (0x4A, 0), (8, clamp), (0x14, 0)]
        if tex0:
            r.append((6, tex0))
        r.append((0, 6 | (tex0 is not None) << 4 | blend << 6 | 1 << 8))
        for (x, y), (u, v) in ((rect[:2], uv[:2]), (rect[2:], uv[2:])):
            r += [(1, R.getrandbits(32) | 0x3F800000 << 32), (3, u * 16 | v * 16 << 16), (5, (OX + x * 16) & 0xFFFF | ((OY + y * 16) & 0xFFFF) << 16)]
        return registers(r)

    def slow(page, y0=0, y1=448):
        return b''.join(sprite(0, 8, 511, 447, (0, y0, 512, y1), tex(page, 8, 0, 9, 9), 0, 1, (0, y0, 512, y1)) for _ in range(6))

    def up(page, psm, bpp, w, h, width, x=0, y=0):
        return upload(R.randbytes((w * h * bpp // 8 + 15) // 16 * 16), page * 32, width, w, h, psm, x, y)

    out = []
    for k in range(12):
        p = 340 + k * 8
        q = p + 4
        wide = sprite(p, 2, 191, 63, (0, 0, 192, 32))  # 192 wide in a buffer 128 wide: columns 128.. of rows 0-31 are columns 0.. of rows 32-63
        full = lambda a, b: sprite(b, 2, 127, 63, (0, 0, 128, 64), tex(a, 2, 0, 7, 6), 0, 0, (0, 0, 128, 64))
        region = 2 | 2 << 2 | 191 << 14 | 63 << 34
        out.append(R.choice([
            lambda: slow(112, 0, 32) + wide + full(p, q),
            lambda: slow(112, 32, 64) + full(p, q) + wide,
            lambda: slow(112, 0, 32) + wide + sprite(p, 2, 127, 63, (0, 32, 64, 64)),
            lambda: slow(112, 32, 64) + sprite(p, 2, 127, 63, (0, 32, 128, 64)) + sprite(q, 2, 127, 63, (0, 0, 128, 32), tex(p, 2, 0, 7, 6), region, 0, (64, 0, 192, 32)),
            lambda: slow(p + 6) + up(p + 6, 0, 32, 64, 32, 1) + up(p, 0, 32, 128, 64, 2, 16, 16),
            lambda: slow(300) + up(q, 0, 32, 64, 32, 1) + sprite(p, 2, 191, 63, (0, 0, 192, 64)) + sprite(200, 1, 63, 31, (0, 0, 64, 32), tex(q, 1, 0, 6, 5), 0, 0, (0, 0, 64, 32)) +
            sprite(q, 1, 63, 31, (0, 0, 64, 32)),
            lambda: slow(300) + sprite(0, 8, 511, 447, (0, 0, 512, 448), tex(p, 1, 0, 6, 6), region, 0, (0, 0, 192, 64)) + up(p + 3, 0, 32, 64, 32, 1),
            lambda: slow(p + 1) + up(p + 1, 0, 32, 64, 32, 1) + up(p, 0x13, 8, 128, 128, 3)])())
    return b''.join(out)


def draw(exe, folder, workers, passes, how, env):
    """{hash: passes}"""
    e = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | dict(PS2X_GS_WORKERS=str(workers)) | env
    r = subprocess.run([str(exe), how, str(passes), str(folder / 'list.bin')], capture_output=True, text=True, errors='replace', env=e, timeout=600)
    if 'CHECK' in r.stdout + r.stderr:
        raise c.Stop('A check inside the drawing code failed:\n' + '\n'.join(l for l in (r.stdout + r.stderr).splitlines() if 'CHECK' in l)[:500])
    found = {h: int(n) for h, n in re.findall(r'vram=(\w+):(\d+)', r.stdout)}
    if not found:
        raise c.Stop(f'{exe} did not work (code {r.returncode}): {(r.stdout + r.stderr)[-300:]}')
    return found


def main():
    p = c.parser(__doc__)
    p.add_argument('kind', choices=('sprites', 'palettes', 'edge'))
    p.add_argument('lists', type=int)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--gpu', default='cpu', choices=('cpu', 'amd', 'nvidia', 'intel'), help='let the graphics chip draw too, as in the game')
    p.add_argument('--exe', default=str(c.TEST / 'bin/replay.exe'))
    p.add_argument('--other', metavar='EXE', help='the version that draws with one thread (default: the same)')
    p.add_argument('--env', action='append', metavar='A=1;B=2')
    o = p.parse_args()
    for x in (o.exe, o.other or o.exe):
        if not Path(x).is_file():
            raise c.Stop(f'{x} is missing: py tools/dev/testbuild.py replay')
    folder = c.TEST / 'lists' / f'{o.kind}-{o.seed}'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'list.bin').write_bytes(random.Random(o.seed).randbytes(4 << 20))
    make = dict(sprites=sprites, palettes=palettes, edge=edge)[o.kind]
    count, passes = (max(1, o.lists // 10), 10) if o.kind == 'edge' else (o.lists, 1)
    bad, seen = 0, set()
    for i in range(count):
        (folder / 'list.bin.gif').write_bytes(make(random.Random(o.seed * 100000 + i)))
        want, = draw(o.other or o.exe, folder, 1, 1, 'cpu', ONE_THREAD)
        got = draw(o.exe, folder, 8, passes, o.gpu, c.pairs(o.env))
        seen.add(want)
        wrong = sum(n for h, n in got.items() if h != want)
        if wrong:
            bad += 1
            shutil.copy(folder / 'list.bin.gif', folder / f'different-{i}.gif')
            print(f'list {i}: {wrong} of {passes} passes gave another picture ({", ".join(got)} instead of {want}), kept as {folder / f"different-{i}.gif"}', flush=True)
            if bad > 5:
                break
    print(f'{o.kind}, seed {o.seed}: {i + 1} lists, {passes} passes each, {bad} different; {len(seen)} different pictures among them')
    return 1 if bad else 0


if __name__ == '__main__':
    c.main(main)

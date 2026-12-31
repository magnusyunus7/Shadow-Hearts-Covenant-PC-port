"""Lists the areas of the game, read from your own disc image (the names are not in the repository).

  py tools/dev/run/areas.py 1 > out/test/areas1.txt      areas of the story of disc 1
  py tools/dev/run/areas.py 2 > out/test/areas2.txt      areas of the story of disc 2
  py tools/dev/run/areas.py 1 --all                      with the developers' test areas and those never tried in a tour
  py tools/dev/run/areas.py 1 --every 6                  every 6th area, for a short tour
tour.py and compare.py take such a list."""
import struct
import sys
from collections import deque
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

LETTERS = '.0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_'
DISC2 = set('RE YO MI TD IK MU GI AI DH KA KT IN ZI ED FU GB QG SE SO AG'.split())  # both discs hold all areas; these play on disc 2
# Not in the tours made so far; whether they show a picture is not known.
UNTRIED = set('AP_01_U GT_00_U HUB_NA MOVIE ND_10_U ND_11_U ND_12_U ND_13_U PE_03_N IK_00_M'.split())


def decode(b):
    """A name of up to 12 letters in 8 bytes, 40 possible letters each."""
    high, low = struct.unpack('>II', b)
    top, words, s = high >> 16, (high & 0xFFFF, low >> 16, low & 0xFFFF), ''
    for k in range(3):
        v = (top // 40 ** k % 40) << 16 | words[k]
        for _ in range(4):
            if v % 40:
                s += LETTERS[v % 40 - 1]
            v //= 40
    return s


def files(table):
    """PKFINFO.TBL -> [(package, path)]. Folders are stored one after another, level by level."""
    n = struct.unpack_from('<I', table, 4)[0] // 16
    e = []
    for i in range(n):
        size = struct.unpack_from('<I', table, 28 + 16 * i)[0]
        e.append((decode(table[16 + 16 * i:24 + 16 * i]), size >> 31, size & 0x7FFFFFFF))
    known, todo, out = {0}, deque([(0, '', None)]), []
    while todo:
        start, prefix, package = todo.popleft()
        i = start
        while i < min((k for k in known if k > start), default=n):
            name, folder, value = e[i]
            if folder:
                at = start + (value >> 4)
                known.add(at)
                todo.append((at, '', name) if package is None else (at, prefix + name + '/', package))
            else:
                out.append((package, prefix + name))
            i += 1
    return out


def areas(disc, everything=False):
    image = build_disc(disc)
    names = sorted({p[4:-4] for k, p in files(image.read(*image.files['PKFINFO.TBL'])) if k == 'FIELD' and p.startswith('MPS/') and p.endswith('.MPS')})
    if everything:
        return names
    return [n for n in names if '_DB' not in n and n not in UNTRIED and (n.split('_')[0] in DISC2) == (disc == 2)]


def build_disc(disc):
    return c.build.open_disc(c.iso(disc), disc)


def main():
    p = c.parser(__doc__)
    p.add_argument('disc', type=int, choices=(1, 2))
    p.add_argument('--all', action='store_true')
    p.add_argument('--every', type=int, default=1, metavar='N')
    o = p.parse_args()
    print('\n'.join(areas(o.disc, o.all)[::o.every]))


if __name__ == '__main__':
    c.main(main)

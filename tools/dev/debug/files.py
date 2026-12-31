"""The game's archive files: which files are in the .PKB packages of a disc, and getting them out.

  py tools/dev/debug/files.py list                        all paths, with package, place and size
  py tools/dev/debug/files.py list --find GY_05           only paths with this text
  py tools/dev/debug/files.py out out/test/files MAP      files of one package (or all) into a folder
  py tools/dev/debug/files.py scan                        what kind of file: program parts, archives

--disc 2 for the second disc. The files are the game's: never put them, or lists of their names, into the repository.
PKFINFO.TBL holds 16 bytes per file: 8 bytes of name (12 letters in base 40), place and size, both with the folders in between."""
import collections
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

LETTERS = '.0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_'


def name(b):
    high, low = struct.unpack('>II', b)
    parts, tops = (high & 0xFFFF, low >> 16, low & 0xFFFF), (high >> 16) % 64000
    out = ''
    for k, part in enumerate(parts):
        v = tops // 40 ** k % 40 << 16 | part
        out += ''.join(LETTERS[x - 1] for x in (v // 40 ** i % 40 for i in range(4)) if x)
    return out


def files(table):
    """(path, package, place, size). Lists lie one after another; a folder's own list starts at a distance from the list the folder is in."""
    rows = []
    for i in range(struct.unpack_from('<I', table, 4)[0] // 16):
        e = table[16 + i * 16:32 + i * 16]
        place, size = struct.unpack_from('<II', e, 8)
        rows.append((name(e[:8]), size >> 31, place, size & 0x7FFFFFFF))
    starts, todo, out = {0}, collections.deque([(0, '', None, 0)]), []
    while todo:
        start, folder, package, base = todo.popleft()
        i = start
        while i < min((s for s in starts if s > start), default=len(rows)):
            n, is_folder, place, size = rows[i]
            if is_folder:
                starts.add(start + (size >> 4))
                todo.append((start + (size >> 4), '', n, 0) if package is None else (start + (size >> 4), f'{folder}{n}/', package, base + place * 16))
            else:
                out.append((folder + n, package, base + place * 16, size))
            i += 1
    return out


def main():
    p = c.parser(__doc__)
    p.add_argument('what', choices=('list', 'out', 'scan'))
    p.add_argument('to', nargs='?')
    p.add_argument('package', nargs='*')
    p.add_argument('--find', default='')
    p.add_argument('--disc', type=int, choices=(1, 2), default=1)
    o = p.parse_args()
    disc = c.build.open_disc(c.iso(o.disc), o.disc)
    at = {Path(n).name: v for n, v in disc.files.items()}
    if 'PKFINFO.TBL' not in at:
        raise c.Stop('PKFINFO.TBL is not on this disc')
    found = [f for f in files(disc.read(*at['PKFINFO.TBL'])) if o.find.upper() in f[0]]
    if o.what == 'list':
        for path, package, place, size in found:
            print(f'{package or "-":9} {place:#011x} {size:#010x}  {path}')
        return
    if o.what == 'out' and not o.to:
        p.error('into which folder?')
    kinds = collections.Counter()
    for path, package, place, size in found:
        if package is None or f'{package}.PKB' not in at or (o.package and package not in map(str.upper, o.package)):
            continue
        disc.f.seek(at[f'{package}.PKB'][0] * 2048 + place)
        data = disc.f.read(16 if o.what == 'scan' else size)
        if o.what == 'out':
            f = Path(o.to) / package / path
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(data)
            kinds['files'] += 1
        elif data[:4] in (b'MWo3', b'\x7fELF'):
            print('program part:', package, path)
            kinds['program part'] += 1
        else:
            tag = data[8:12].rstrip(b'\0')
            kinds['archive ' + tag.decode() if tag.isalpha() and 0 < struct.unpack_from('<I', data, 0)[0] < 4096 else 'other'] += 1
    print(dict(kinds))


if __name__ == '__main__':
    c.main(main)

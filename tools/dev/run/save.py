"""Looks at a save, starts it in another area, or moves a story scene from an F9 capture into it. The original is never changed.

  py tools/dev/run/save.py show saves\\mc0\\BASLUS-21041-SH2\\SH2-003
  py tools/dev/run/save.py area <save> RE_00_U out\\test\\at-re           copy that starts in another area
  py tools/dev/run/save.py differ <save> captures\\capture_1.bin.ram       story flags that differ in the dump: "offset save dump"
  py tools/dev/run/save.py flags <save> captures\\capture_1.bin.ram out\\test\\scene 22e2 22e8   copy with these bytes from the dump

A story scene that a later save cannot reach any more plays again with the few flag bytes of a dump made inside it: list the
bytes with "differ", take over a few at a time, load the copy with play.py --save and --pad run/pads/talk.pad.
play.py needs the save in the folder of a card; "area" and "flags" copy the other card files next to the new one."""
import shutil
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

SIZE, AREA, PLACE = 12332, 0x220C, 0x2244  # file size, area name (16 bytes), position in the area
RAM = 0x100100    # where the game keeps this block in its memory
FLAGS = (0x2200, 0x2C00)


def total(d):
    return sum(d[4:]) & 0xFFFFFFFF


def load(path):
    d = bytearray(Path(path).read_bytes())
    if len(d) != SIZE or struct.unpack_from('<I', d)[0] != total(d):
        raise c.Stop(f'{path} is not a whole save of the game ({SIZE} bytes with a right sum).')
    return d


def dump(path):
    d = Path(path).read_bytes()
    if len(d) != 32 << 20:
        raise c.Stop(f'{path} is not a memory dump (32 MB; F9 writes it as <capture>.ram).')
    return d[RAM:RAM + SIZE]


def name(d):
    return bytes(d[AREA:AREA + 16]).split(b'\0')[0].decode('ascii', 'replace')


def store(d, source, folder):
    folder = Path(folder)
    if folder.exists() and any(folder.iterdir()):
        raise c.Stop(f'{folder} is not empty; choose a new folder.')
    folder.mkdir(parents=True, exist_ok=True)
    for n in (c.CARD, 'SH2.ICO', 'icon.sys'):
        if (Path(source).parent / n).is_file():
            shutil.copy(Path(source).parent / n, folder / n)
    struct.pack_into('<I', d, 0, total(d))
    (folder / 'SH2-000').write_bytes(d)
    print(f'{folder / "SH2-000"}: area {name(d)}')


def main():
    p = c.parser(__doc__)
    p.add_argument('what', choices=('show', 'area', 'differ', 'flags'))
    p.add_argument('save')
    p.add_argument('more', nargs='*')
    o = p.parse_args()
    d, m = load(o.save), o.more
    if len(m) != {'show': 0, 'area': 2, 'differ': 1}.get(o.what, max(3, len(m))):
        p.error('wrong number of arguments, see the examples')
    if o.what == 'show':
        print(f'area {name(d)}')
    elif o.what == 'area':
        d[AREA:AREA + 16] = m[0].upper().encode('ascii').ljust(16, b'\0')
        d[PLACE:PLACE + 8] = bytes(8)
        store(d, o.save, m[1])
    elif o.what == 'differ':
        r = dump(m[0])
        print(f'save: {name(d)}, dump: {name(r)}')
        for i in range(*FLAGS):
            if d[i] != r[i]:
                print(f'{i:04x} {d[i]:02x} {r[i]:02x}')
    else:
        r = dump(m[0])
        for x in m[2:]:
            i = int(x, 16)
            if not 4 <= i < SIZE:
                raise c.Stop(f'{x}: offsets are between 4 and {SIZE:x}')
            d[i] = r[i]
        store(d, o.save, m[1])


if __name__ == '__main__':
    c.main(main)
